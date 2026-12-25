cmake_minimum_required(VERSION 3.22)
project(mesh C CXX)
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
find_package(SDL2 REQUIRED)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.90.9
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)
add_executable(Mesh WIN32
  ${SRC}/math3d.c ${SRC}/map_scene.c ${SRC}/mesh_edit.c ${SRC}/undo.c
  ${SRC}/project_io.c ${SRC}/import.c ${SRC}/walk_mode.c ${SRC}/export.c
  ${SRC}/select.c ${SRC}/viewport.c ${SRC}/ui.cpp ${SRC}/main.cpp
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(Mesh PRIVATE ${SRC} ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_options(Mesh PRIVATE -static -s)
target_link_libraries(Mesh PRIVATE mingw32 SDL2::SDL2main SDL2::SDL2-static opengl32 comdlg32)
