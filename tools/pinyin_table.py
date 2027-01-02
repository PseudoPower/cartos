#!/usr/bin/env python3
"""Writes modules/ui_lvgl/uil_pinyin_table.h: the characters of GB 2312 by syllable.

Readings come from the transform macOS has for Mandarin (ICU), so this runs on a
Mac only; the result is kept in the repository. Within a syllable the characters
written most often come first, then the two levels of GB 2312.
"""
import ctypes
import pathlib
import unicodedata

OFTEN = (
    "的一是了我不人在他有这个上们来到时大地为子中你说生国年着就那和要她出也得里后自以会家可下而过天去能对小多然于心学么之都好看起发当没成只如事把还用第样道想作种开"
    "美总从无情己面最女但现前些所同日手又行意动方期它头经长儿回位分爱老因很给名法间斯知世什两次使身者被高已亲其进此话常与活正感见明问力理尔点文几定本公特做外孩相西果"
    "走将月十实向声车全信重三机工物气每并别真打太新比才便夫再书部水像眼等体却加电主界门利海受听表德少克代员许先口由死安写性马光白或住难望教命花结乐色更拉东神记处让母"
    "父应直字场平报友关放至张认接告入笑内英军候民岁往何度山觉路带万男边风解叫任金快原吃妈变通师立象数四失满战远格士音轻目条呢病始达深完今提求清王化空业思切怎非找片"
    "罗钱吗语元喜曾离飞科言干流欢约各即指合反题必该论交终林请医晚制球决传画保读运及则房早院量苦火布品近坐产答星精视五连司巴奇管类未朋且婚台夜青北队久乎越观落尽形影"
    "红爸百令周吧识步希亚术留市半热送兴造谈容极随演收首根讲整式取照办强石古华拿计您装似足双妻尼转诉米称丽客南领节衣站黑刻统断福城故历惊脸选包紧争另建维绝树系伤示愿"
    "持千史谁准联妇纪基买志静阿诗独复痛消社算义竟确酒需单治卡幸兰念举仅钟怕共毛句息功官待究跟穿室易游程号居考突皮哪费倒价图具刚脑永歌响商礼细专黄块脚味灵改据般破引"
    "食仍存众注笔甚某沉血备习校默务土微娘须试怀料调广苏显赛查密议底列富梦错座参八除跑亮假印设线温虽掉京初养香停际致阳纸李纳验助激够严证帝饭忘趣支春集丈木研班普导顿"
    "睡展跳获艺六波察群皇段急庭创区奥器谢弟店否害草排背止组州朝封睛板角况曲馆育忙质河续哥呼若推境遇雨标姐充围案伦护冷警贝著雪索剧啊船险烟依斗值帮汉慢佛肯闻唱沙局伯"
    "族低玩资屋击速顾泪洲团圣旁堂兵七露园牛哭旅街劳型烈姑陈莫鱼异抱宝权鲁简态级票怪寻杀律胜份汽右洋范床舞秘午登楼贵吸责例追较职属渐左录丝牙党继托赶章智冲叶胡吉卖坚"
    "喝肉遗救修松临藏担戏善卫药悲敢靠伊村戴词森耳差短祖云规窗散迷油旧适乡架恩投弹铁博雷府压超负勒杂醒洗采毫嘴毕九冰既状乱景席珍童顶派素脱农疑练野按犯拍征坏骨余承置"
    "彩灯巨琴免环姆暗换技翻束增忍餐洛塞缺忆判欧层付阵玛批岛项狗休懂武革良恶恋委拥娜妙探呀营退摇弄桌熟诺宣银势奖宫忽套康供优课鸟喊降夏困刘罪亡鞋健模败伴守挥鲜财孤枪"
    "禁恐伙杰迹妹遍盖副坦牌江顺秋萨菜划授归浪凡预奶雄升编典袋莱含盛济蒙棋端腿招释介烧误"
)
# Other readings people look for; the first argument is the character.
ALSO = (
    "了liao 着zhuo 着zhao 地di 得dei 长chang 行hang 重chong 还huan 都du 会kuai 乐yue 觉jiao 和huo 没mo "
    "大dai 便pian 调tiao 传zhuan 弹dan 单shan 单chan 曾zeng 参shen 参cen 差chai 差ci 角jue 给ji 系ji 血xie "
    "露lou 色shai 薄bao 藏zang 朝zhao 降xiang 模mu 宿xiu 省xing 什shi 提di 落la 落lao 率shuai 解xie 仔zai "
    "的di 呢ni 哪nei 那nei 这zhei 谁shei 吓he 薄bo 剥bao 剥bo 削xiao 削xue 嚼jue 嚼jiao 熟shou 贾gu 贾jia 尾yi 辟bi "
    "扁pian 炮bao 泊po 泊bo 卜bo 卜bu 刹sha 刹cha 厦xia 厦sha 匙chi 匙shi 臭xiu 畜xu 畜chu 幢chuang 幢zhuang 番pan 否pi 轧zha 轧ya "
    "巷hang 核hu 嘿hei 壳qiao 壳ke 拗niu 拗ao 宁ning 迫pai 屏bing 瀑bao 栖xi 奇ji 茄jia 雀que 塞se 塞sai 杉sha 沈chen 食si 拾shi 似shi 似si "
    "遂sui 校jiao 叶xie 遗wei 殷yan 育yo 脏zang 扎za 扎zha 轧ga 粘nian 粘zhan 症zheng 中zhong 种zhong 祝zhu 爪zhao 爪zhua 柏bai 柏bo 伯bai "
    "秘bi 秘mi 嗯en 噢o 哦o 唉ai 欸ei 诶ei 喔wo 吁yu 吁xu 折she 折zhe 识zhi 圈juan 圈quan 卷juan 强jiang 强qiang 曲qu 仇qiu 仇chou 盛cheng 盛sheng 乘sheng 尽jin "
    "虹jiang 度duo 度du 恶wu 恶e 阿e 阿a 吧ba 吗ma 呀ya 万mo 无wu 蔓wan 蔓man 秤cheng 隽juan 隽jun 咽ye 咽yan 拓ta 拓tuo 翟zhai 翟di 尉yu 尉wei 车ju 车che 石dan 石shi 臂bei 臂bi 说shui 谷yu 谷gu"
)


def gb2312():
    for high in range(0xB0, 0xF8):
        for low in range(0xA1, 0xFF):
            try:
                yield bytes((high, low)).decode("gb2312")
            except UnicodeDecodeError:
                pass


def reader():
    cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    utf8, p = 0x08000100, ctypes.c_void_p
    cf.CFStringCreateWithCString.restype = p
    cf.CFStringCreateWithCString.argtypes = [p, ctypes.c_char_p, ctypes.c_uint32]
    cf.CFStringCreateMutableCopy.restype = p
    cf.CFStringCreateMutableCopy.argtypes = [p, ctypes.c_long, p]
    cf.CFStringTransform.argtypes = [p, p, p, ctypes.c_bool]
    cf.CFStringGetCString.argtypes = [p, ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]
    cf.CFRelease.argtypes = [p]
    how = p.in_dll(cf, "kCFStringTransformMandarinLatin")

    def read(ch):
        made = cf.CFStringCreateWithCString(None, ch.encode(), utf8)
        text = cf.CFStringCreateMutableCopy(None, 0, made)
        cf.CFStringTransform(text, None, how, False)
        buf = ctypes.create_string_buffer(64)
        cf.CFStringGetCString(text, buf, len(buf), utf8)
        cf.CFRelease(text)
        cf.CFRelease(made)
        # Tones go, the two dots of u become v.
        flat = unicodedata.normalize("NFD", buf.value.decode()).replace("u\u0308", "v")
        return "".join(c for c in flat if c.isascii() and c.isalpha()).lower()

    return read


def main():
    read, by = reader(), {}
    rank = {c: i for i, c in reversed(list(enumerate(OFTEN)))}
    chars = list(gb2312())
    for c in chars:
        s = read(c)
        assert 0 < len(s) <= 6, (c, s)
        by.setdefault(s, []).append(c)
    for s, chosen in by.items():
        chosen.sort(key=lambda c: (rank.get(c, len(OFTEN)), chars.index(c)))
    for entry in ALSO.split():
        c, s = entry[0], entry[1:]
        # The rarer reading comes after what is common there.
        row = by.setdefault(s, [])
        if c not in row:
            common = sum(x in rank for x in row)
            row.insert(common if c in rank else min(len(row), common + 3), c)
    for s in ("m", "ng"):  # nobody finds those there
        by.pop(s, None)
    out = ["/* Made by tools/pinyin_table.py. */", "static const struct { char name[7]; uint16_t from; } syllables[] = {"]
    flat, line = [], "   "
    for s in sorted(by):
        item = f' {{"{s}", {len(flat)}u}},'
        if len(line) + len(item) > 118:
            out.append(line)
            line = "   "
        line += item
        flat += by[s]
    out += [line, "};", "static const uint16_t characters[] = {"]
    for i in range(0, len(flat), 14):
        out.append("    " + " ".join(f"0x{ord(c):04X}," for c in flat[i:i + 14]))
    out += ["};", ""]
    path = pathlib.Path(__file__).resolve().parent.parent / "modules/ui_lvgl/uil_pinyin_table.h"
    path.write_text("\n".join(out), encoding="utf-8")
    print(f"{len(by)} syllables, {len(flat)} characters")
    for s in ("de", "shi", "wo", "nv", "hao", "yi"):
        print(s, "".join(by[s][:12]))


if __name__ == "__main__":
    main()
