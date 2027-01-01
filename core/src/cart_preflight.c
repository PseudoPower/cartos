#include "cart_internal.h"

static bool bounded_nonempty_str(const char *s, size_t cap, size_t *out_len)
{
    if (!s) return false;
    const char *end = memchr(s, 0, cap);
    if (!end || end == s) return false;
    if (out_len) *out_len = (size_t)(end - s);
    return true;
}

static void init_diag(cart_preflight_diag_t *diag,
                      const char *expected_app_id,
                      cart_preflight_reason_t reason)
{
    *diag = (cart_preflight_diag_t){.reason = reason};
    size_t len = 0u;
    if (bounded_nonempty_str(expected_app_id, CART_APP_ID_MAX, &len)) {
        memcpy(diag->app_id, expected_app_id, len);
    }
}

static bool validate_dep_list(const cart_svc_dep_t *list, uint8_t count)
{
    for (uint8_t i = 0; i < count; ++i) {
        if (!bounded_nonempty_str(list[i].name, CART_SVC_NAME_MAX, NULL)) return false;
        if (list[i].major_ver == 0u) return false;
        for (uint8_t j = 0; j < i; ++j) {
            if (strcmp(list[i].name, list[j].name) == 0) return false;
        }
    }
    return true;
}

static bool validate_manifest_structure(const char *expected_app_id,
                                        const cart_manifest_t *m,
                                        bool is_xip)
{
    size_t exp_len = 0u, man_len = 0u;
    if (!bounded_nonempty_str(expected_app_id, CART_APP_ID_MAX, &exp_len)) return false;
    if (!bounded_nonempty_str(m->id, CART_APP_ID_MAX, &man_len)) return false;
    if (exp_len != man_len || memcmp(expected_app_id, m->id, exp_len) != 0) return false;
    if (m->abi_ver == 0u) return false;
    if (m->arch != CART_ARCH_NATIVE && m->arch != CART_ARCH_RV32IM) return false;
    if (m->arch == CART_ARCH_NATIVE && m->image_bytes != 0u) return false;
    if (is_xip && m->image_bytes != 0u) return false;
    if (!is_xip && m->arch != CART_ARCH_NATIVE && m->image_bytes == 0u) return false;
    if (m->req_count > CART_MANIFEST_MAX_REQ || m->opt_count > CART_MANIFEST_MAX_OPT) {
        return false;
    }
    if (m->resources.host_memory_preferred_bytes != 0u &&
        m->resources.host_memory_preferred_bytes < m->resources.host_memory_min_bytes) {
        return false;
    }
    if (!validate_dep_list(m->requires_svc, m->req_count)) return false;
    if (!validate_dep_list(m->optional_svc, m->opt_count)) return false;

    for (uint8_t i = 0; i < m->req_count; ++i) {
        for (uint8_t j = 0; j < m->opt_count; ++j) {
            if (strcmp(m->requires_svc[i].name, m->optional_svc[j].name) == 0) {
                return false;
            }
        }
    }
    return true;
}

cart_err_t cart_service_check_dep(const cart_host_t *host,
                                  const char *app_id,
                                  const char *svc_name,
                                  uint16_t major_ver,
                                  uint16_t *out_svc_id,
                                  uint16_t *out_highest_ver)
{
    bool found_name = false;
    uint16_t highest_ver = 0u;
    uint16_t exact_id = 0u;

    for (uint16_t i = 0; i < CART_SERVICE_CAP; ++i) {
        const cart_service_t *svc = host->services[i];
        if (!svc || !svc->name) continue;
        if (strcmp(svc->name, svc_name) != 0) continue;
        found_name = true;
        if (svc->version > highest_ver) highest_ver = svc->version;
        if (svc->version == major_ver) exact_id = (uint16_t)(i + 1u);
    }

    if (out_highest_ver) *out_highest_ver = highest_ver;
    if (!found_name) return CART_ERR_NOT_FOUND;
    if (!exact_id) return CART_ERR_VERSION;
    if (app_id && host->cfg.authorize_svc &&
        !host->cfg.authorize_svc(host->cfg.authorize_ctx, app_id, svc_name, major_ver)) {
        return CART_ERR_DENIED;
    }
    if (out_svc_id) *out_svc_id = exact_id;
    return CART_OK;
}

static void check_dep_array(const cart_host_t *host,
                            const char *expected_app_id,
                            const cart_svc_dep_t *deps,
                            uint8_t count,
                            bool optional,
                            cart_preflight_diag_t *first,
                            cart_preflight_visit_fn visit,
                            void *visit_ctx)
{
    for (uint8_t i = 0; i < count; ++i) {
        uint16_t highest_ver = 0u;
        const cart_err_t err = cart_service_check_dep(
            host, expected_app_id, deps[i].name, deps[i].major_ver, NULL, &highest_ver);
        if (err == CART_OK) continue;

        cart_preflight_diag_t issue;
        cart_preflight_reason_t reason = CART_PF_SVC_MISSING;
        uint32_t actual = 0u;
        if (err == CART_ERR_VERSION) {
            reason = CART_PF_SVC_VER_MISMATCH;
            actual = highest_ver;
        } else if (err == CART_ERR_DENIED) {
            reason = CART_PF_SVC_DENIED;
            actual = deps[i].major_ver;
        }
        init_diag(&issue, expected_app_id, reason);
        const size_t nlen = strlen(deps[i].name);
        memcpy(issue.detail_name, deps[i].name, nlen);
        issue.expected = deps[i].major_ver;
        issue.actual = actual;
        cart_report_issue(first, visit, visit_ctx, &issue, optional);
    }
}

static cart_err_t reason_to_err(cart_preflight_reason_t reason, cart_err_t io_err)
{
    switch (reason) {
    case CART_PF_OK:                   return CART_OK;
    case CART_PF_LOAD_ERROR:           return io_err != CART_OK ? io_err : CART_ERR_IO;
    case CART_PF_MANIFEST_INVALID:
    case CART_PF_ARCH_MISMATCH:        return CART_ERR_INVALID;
    case CART_PF_ABI_MISMATCH:
    case CART_PF_SVC_VER_MISMATCH:     return CART_ERR_VERSION;
    case CART_PF_RAM_EXCEEDED:
    case CART_PF_IMAGE_EXCEEDED:       return CART_ERR_NOMEM;
    case CART_PF_HOST_MEMORY_EXCEEDED: return CART_ERR_QUOTA;
    case CART_PF_SVC_MISSING:          return CART_ERR_NOT_FOUND;
    case CART_PF_SVC_DENIED:           return CART_ERR_DENIED;
    default:                           return CART_ERR_INVALID;
    }
}

cart_err_t cart_host_check_manifest(const cart_host_t *host,
                                    const char *expected_app_id,
                                    const cart_manifest_t *manifest,
                                    bool is_xip,
                                    cart_preflight_diag_t *out_first,
                                    cart_preflight_visit_fn visit,
                                    void *visit_ctx,
                                    uint32_t *out_grant_bytes)
{
    if (out_grant_bytes) *out_grant_bytes = 0u;
    cart_preflight_diag_t first;
    init_diag(&first, expected_app_id, CART_PF_OK);

    if (!host || !manifest || !validate_manifest_structure(expected_app_id, manifest, is_xip)) {
        cart_preflight_diag_t bad;
        init_diag(&bad, expected_app_id, CART_PF_MANIFEST_INVALID);
        cart_report_issue(&first, visit, visit_ctx, &bad, false);
        if (out_first) *out_first = first;
        return CART_ERR_INVALID;
    }

    cart_preflight_diag_t issue;
    if (manifest->abi_ver != host->cfg.supported_abi_ver) {
        init_diag(&issue, expected_app_id, CART_PF_ABI_MISMATCH);
        issue.expected = manifest->abi_ver;
        issue.actual = host->cfg.supported_abi_ver;
        cart_report_issue(&first, visit, visit_ctx, &issue, false);
    }

    if (manifest->arch != host->cfg.runner_arch) {
        init_diag(&issue, expected_app_id, CART_PF_ARCH_MISMATCH);
        issue.expected = manifest->arch;
        issue.actual = host->cfg.runner_arch;
        cart_report_issue(&first, visit, visit_ctx, &issue, false);
    }

    if (host->cfg.max_app_ram_bytes != 0u && manifest->ram_bytes > host->cfg.max_app_ram_bytes) {
        init_diag(&issue, expected_app_id, CART_PF_RAM_EXCEEDED);
        issue.expected = manifest->ram_bytes;
        issue.actual = host->cfg.max_app_ram_bytes;
        cart_report_issue(&first, visit, visit_ctx, &issue, false);
    }

    if (!is_xip && host->cfg.max_app_image_bytes != 0u &&
        manifest->image_bytes > host->cfg.max_app_image_bytes) {
        init_diag(&issue, expected_app_id, CART_PF_IMAGE_EXCEEDED);
        issue.expected = manifest->image_bytes;
        issue.actual = host->cfg.max_app_image_bytes;
        cart_report_issue(&first, visit, visit_ctx, &issue, false);
    }

    uint32_t planned_grant = 0u;
    const cart_err_t mem_err = cart_mem_plan(&host->cfg.memory, manifest, &issue, &planned_grant);
    if (mem_err != CART_OK) {
        init_diag(&issue, expected_app_id,
                  mem_err == CART_ERR_QUOTA ? CART_PF_HOST_MEMORY_EXCEEDED : CART_PF_MANIFEST_INVALID);
        if (mem_err == CART_ERR_QUOTA) {
            issue.expected = manifest->resources.host_memory_min_bytes;
            issue.actual = host->cfg.memory.app_pool_bytes < host->cfg.memory.max_app_host_bytes
                               ? host->cfg.memory.app_pool_bytes
                               : host->cfg.memory.max_app_host_bytes;
        }
        cart_report_issue(&first, visit, visit_ctx, &issue, false);
    }

    check_dep_array(host, expected_app_id, manifest->requires_svc, manifest->req_count,
                    false, &first, visit, visit_ctx);
    check_dep_array(host, expected_app_id, manifest->optional_svc, manifest->opt_count,
                    true, &first, visit, visit_ctx);

    if (out_first) *out_first = first;
    if (first.reason == CART_PF_OK) {
        if (out_grant_bytes) *out_grant_bytes = planned_grant;
        return CART_OK;
    }
    return reason_to_err(first.reason, first.io_err);
}
