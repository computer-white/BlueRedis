function(add_blue_example target)
    cmake_parse_arguments(ARG "" "SUBDIR" "SOURCES;EXTRA_SOURCES" ${ARGN})
    if(NOT ARG_SUBDIR)
        set(ARG_SUBDIR ${target})
    endif()

    if(ARG_SOURCES)
        set(_srcs ${ARG_SOURCES})
    else()
        file(GLOB_RECURSE _srcs CONFIGURE_DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/${ARG_SUBDIR}/*.cpp
        )
    endif()

    if(ARG_EXTRA_SOURCES)
        list(APPEND _srcs ${ARG_EXTRA_SOURCES})
    endif()

    add_executable(${target} ${_srcs})
    target_link_libraries(${target} PRIVATE blue_static)
    
endfunction()

add_blue_example(blueSpider SUBDIR spider)
add_blue_example(blueTodo SUBDIR todo)
add_blue_example(blueChat SUBDIR websocket_chat
                EXTRA_SOURCES todo/todo_static_handler.cpp)