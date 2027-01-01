# cmake -DOUT=book.txt -P make_book.cmake: eleven short chapters and a long one.
set(pool
    "天色将晚，河面上浮起一层薄雾，渡口的灯一盏接一盏亮了起来。"
    "“你还记得那封信吗？”她把杯子推到桌子中央，没有抬头。"
    "他在笔记本上写下一行字：Every book is a quiet machine，然后合上了它。"
    "屋檐下的风铃响了三声，巷子里有人推着自行车慢慢走过，车铃也跟着响了一下。"
    "地图上没有这条路，可是脚下的石板分明已经被人踩得发亮。"
    "清晨六点二十分，第一班列车进站，站台上只有两个人和一只猫。"
    "没有人回答。")
set(numerals 一 二 三 四 五 六 七 八 九 十 十一 十二)
set(text "")
set(seed 7)
set(chapter 0)
foreach(n ${numerals})
    string(APPEND text "第${n}章 渡口\n\n")
    set(paragraphs 9)
    if(chapter EQUAL 5)
        set(paragraphs 260)
    endif()
    foreach(p RANGE 1 ${paragraphs})
        math(EXPR sentences "${seed} % 5 + 1")
        foreach(s RANGE 1 ${sentences})
            math(EXPR seed "(${seed} * 1103 + 12345) % 65521")
            math(EXPR pick "${seed} % 7")
            list(GET pool ${pick} sentence)
            string(APPEND text "${sentence}")
        endforeach()
        string(APPEND text "\n\n")
    endforeach()
    math(EXPR chapter "${chapter} + 1")
endforeach()
file(WRITE ${OUT} "${text}")
