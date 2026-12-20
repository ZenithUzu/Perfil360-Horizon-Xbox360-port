cmake_minimum_required(VERSION 3.25)
project(perfil360 C)

add_executable(perfil360 src/main.c src/stfs.c src/xdbf.c src/sha1.c src/img.c src/games.c)
set_target_properties(perfil360 PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
target_compile_options(perfil360 PRIVATE -Wall -Wextra -Werror -Wno-format-truncation -Wno-sign-compare)
# The atlas of horizon-v2's images (public domain), from tools/make_assets.py.
set_source_files_properties(src/img.c PROPERTIES COMPILE_DEFINITIONS "ATLAS_BIN=\"${CMAKE_SOURCE_DIR}/assets/atlas.bin\""
	OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/assets/atlas.bin")
target_include_directories(perfil360 PRIVATE src)
xsdk_add_shaders(perfil360 src/img.vert src/img.frag)
xsdk_add_xex(perfil360 NAME "Perfil360")
