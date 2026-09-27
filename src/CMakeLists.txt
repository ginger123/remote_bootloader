# APP_ROLE selects which program to build (set per env in platformio.ini via
# board_build.cmake_extra_args). Each program lives in its own src/<APP_ROLE>/ dir.
if(NOT DEFINED APP_ROLE)
    set(APP_ROLE main_app)
endif()

FILE(GLOB_RECURSE app_sources ${CMAKE_CURRENT_LIST_DIR}/${APP_ROLE}/*.*)

idf_component_register(SRCS ${app_sources}
                       INCLUDE_DIRS ${APP_ROLE})
