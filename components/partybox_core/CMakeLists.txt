# PartyBox core: pure C game and lobby logic.
#
# The component deliberately has no ESP-IDF dependencies so the same sources can
# be compiled and unit tested on a development machine
# (see tests/host and tools/host_test.sh).

idf_component_register(
    SRCS
        "src/bot.c"
        "src/cards.c"
        "src/client.c"
        "src/combo.c"
        "src/config.c"
        "src/doudizhu.c"
        "src/game.c"
        "src/json.c"
        "src/jsonp.c"
        "src/lobby.c"
        "src/niuniu.c"
        "src/paodekuai.c"
        "src/records.c"
        "src/tiles.c"
        "src/utf8.c"
        "src/zhajinhua.c"
        "src/guandan.c"
        "src/mahjong.c"
    INCLUDE_DIRS "include"
)

# Host builds compile the same files without IDF; keep the component's own
# warning settings strict either way.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter)
