#
# Copyright 2026 NXP
#
# SPDX-License-Identifier: Apache-2.0
#

# Compile an eRPC interface file with the erpcgen host tool.
#
# mpipe_erpc_generate(<target> <idl> <out_dir> <sources_var> [C_SERVER])
#
# <target>      Target the generated sources are compiled in
# <idl>         Interface file, named after its program (<program>.erpc)
# <out_dir>     Directory the code is generated in, added to the include path
#               of the target
# <sources_var> Set to the generated C++ sources: the client, the server and
#               the interface classes
# C_SERVER      Add the C wrapper of the server to the sources, for a server
#               written in C that serves one client
#
# The other C wrappers erpcgen generates are not listed: they hold one object
# per interface.
function(mpipe_erpc_generate target idl out_dir sources_var)
  find_program(ERPCGEN erpcgen REQUIRED)
  get_filename_component(program ${idl} NAME_WE)
  set(sources
    ${out_dir}/${program}_client.cpp
    ${out_dir}/${program}_server.cpp
    ${out_dir}/${program}_interface.cpp
  )
  if("C_SERVER" IN_LIST ARGN)
    list(APPEND sources ${out_dir}/c_${program}_server.cpp)
  endif()
  add_custom_command(
    OUTPUT
      ${sources}
      ${out_dir}/${program}_client.hpp
      ${out_dir}/${program}_server.hpp
      ${out_dir}/${program}_interface.hpp
      ${out_dir}/${program}_common.h
      ${out_dir}/c_${program}_server.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
    COMMAND ${ERPCGEN} -g c -o ${out_dir} ${idl}
    DEPENDS ${idl}
    COMMENT "Generating the eRPC code of ${program}"
  )
  add_custom_target(${program}_erpc_gen DEPENDS ${sources})
  add_dependencies(${target} ${program}_erpc_gen)
  target_include_directories(${target} PRIVATE ${out_dir})
  set(${sources_var} ${sources} PARENT_SCOPE)
endfunction()

# Add a function server over eRPC to an application that does not enable the
# Multimedia Pipeline: see include/zephyr/mpipe/erpc/mpipe_erpc_func_server.h.
#
# mpipe_erpc_function_server(<target> [VID] [SERVERS <n>] [C_SETUP])
#
# <target>     Target the sources are compiled in, the application
# VID          Serve the video format interface too, for video functions
# SERVERS <n>  Number of endpoints the application serves, each with a
#              function server of its own. 1 when not given.
# C_SETUP      The application sets its eRPC server up itself, with the C
#              functions of eRPC, as a core without Zephyr does: see
#              include/zephyr/mpipe/erpc/mpipe_erpc_func_c_server.h. One
#              endpoint only.
function(mpipe_erpc_function_server target)
  cmake_parse_arguments(arg "VID;C_SETUP" "SERVERS" "" ${ARGN})
  if(NOT DEFINED arg_SERVERS)
    set(arg_SERVERS 1)
  endif()
  set(dir ${CMAKE_CURRENT_FUNCTION_LIST_DIR})
  set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/mpipe_erpc)
  if(arg_C_SETUP)
    set(c_server C_SERVER)
  else()
    set(c_server)
  endif()

  mpipe_erpc_generate(${target} ${dir}/mpipe_stream.erpc ${out_dir} stream_sources ${c_server})
  target_sources(${target} PRIVATE
    ${stream_sources}
    ${dir}/func_server/mpipe_func_server.c
    ${dir}/func_server/mpipe_erpc_func_calls.c
  )
  target_include_directories(${target} PRIVATE ${dir} ${dir}/vid ${dir}/func_server)

  if(arg_C_SETUP)
    target_sources(${target} PRIVATE ${dir}/func_server/mpipe_erpc_func_c_server.c)
  else()
    target_sources(${target} PRIVATE
      ${dir}/mpipe_erpc_objects.cpp
      ${dir}/func_server/mpipe_erpc_func_server.c
    )
    target_compile_definitions(${target} PRIVATE MPIPE_ERPC_FUNC_SERVERS_NUM=${arg_SERVERS})
  endif()

  if(arg_VID)
    mpipe_erpc_generate(${target}
      ${dir}/vid/mpipe_vid_format.erpc ${out_dir} vid_format_sources ${c_server}
    )
    target_sources(${target} PRIVATE
      ${vid_format_sources}
      ${dir}/func_server/mpipe_func_server_vid.c
      ${dir}/func_server/mpipe_erpc_func_calls_vid.c
    )
    if(NOT arg_C_SETUP)
      target_sources(${target} PRIVATE ${dir}/vid/mpipe_erpc_vid_objects.cpp)
    endif()
    target_compile_definitions(${target} PRIVATE MPIPE_ERPC_FUNC_SERVER_VID)
  endif()
endfunction()
