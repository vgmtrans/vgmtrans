add_executable(vgmtrans-shell)
vgmtrans_enable_project_warnings(vgmtrans-shell)
target_sources(vgmtrans-shell
  PRIVATE
    vgmtrans-shell.cpp
    DBGVGMRoot.cpp
    linenoise.c
    commands.cpp
)

target_include_directories(vgmtrans-shell PUBLIC "${PROJECT_BINARY_DIR}/src")
target_link_libraries(vgmtrans-shell PRIVATE vgmtranscore)
target_compile_features(vgmtrans-shell PRIVATE cxx_std_20)

# The ROM list needs to live next to the executable for development testing
add_custom_command(TARGET vgmtrans-shell POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${PROJECT_SOURCE_DIR}/bin/mame_roms.json"
      $<TARGET_FILE_DIR:vgmtrans-shell>
)

if(INSTALL_SHELL)
  install(TARGETS vgmtrans-shell
          RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  )
endif()
