#ifndef CARTOS_RDR_INFLATE_H
#define CARTOS_RDR_INFLATE_H

#define tinfl_decompress rdr_tinfl_decompress
#define tinfl_decompress_mem_to_heap rdr_tinfl_decompress_mem_to_heap
#define tinfl_decompress_mem_to_mem rdr_tinfl_decompress_mem_to_mem
#define tinfl_decompress_mem_to_callback rdr_tinfl_decompress_mem_to_callback
#define miniz_def_alloc_func rdr_miniz_def_alloc_func
#define miniz_def_free_func rdr_miniz_def_free_func
#define miniz_def_realloc_func rdr_miniz_def_realloc_func
#define mz_adler32       rdr_mz_adler32
#define mz_crc32         rdr_mz_crc32
#define mz_free          rdr_mz_free
#define mz_version       rdr_mz_version
#ifndef MINIZ_NO_MALLOC
#define MINIZ_NO_MALLOC
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#ifndef CARTOS_MINIZ_H /* where another one would be found first */
#define CARTOS_MINIZ_H "miniz.h"
#define CARTOS_MINIZ_C "miniz.c"
#endif
#include CARTOS_MINIZ_H

#endif /* CARTOS_RDR_INFLATE_H */
