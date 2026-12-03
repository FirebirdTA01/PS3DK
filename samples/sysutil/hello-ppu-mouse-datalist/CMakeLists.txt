# hello-ppu-mouse-datalist - buffered mouse input through cellMouseGetDataList.
#
# Reads the per-port list of mouse samples queued since the last call
# (CellMouseDataList), the raw report (CellMouseRawData) and the tablet
# mode information.  With no mouse connected every query reports that,
# and the sample still exits cleanly.
cmake_minimum_required(VERSION 3.20)
project(hello-ppu-mouse-datalist C)

include(ps3-self)

add_executable(hello-ppu-mouse-datalist source/main.c)
target_compile_features(hello-ppu-mouse-datalist PRIVATE c_std_11)

target_link_libraries(hello-ppu-mouse-datalist PRIVATE
    io sysutil rt lv2
)

ps3_add_self(hello-ppu-mouse-datalist)

ps3_add_pkg(hello-ppu-mouse-datalist
    APPID     "SYUT00040"
    CONTENTID "UP0001-SYUT00040_00-PS3DKSAMPLES0000")
