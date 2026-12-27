include(CMakePackageConfigHelpers)

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/tiktokencxx")
set(module_dir "${CMAKE_INSTALL_DATADIR}/tiktokencxx/modules")
set(pc_dir "${CMAKE_INSTALL_LIBDIR}/pkgconfig")

configure_package_config_file(cmake/tiktokencxxConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/tiktokencxxConfig.cmake"
    INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/tiktokencxxConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)

# Keep relative install directories relocatable with cmake --install --prefix.
set(pc_prefix "${CMAKE_INSTALL_PREFIX}")
if(NOT IS_ABSOLUTE "${pc_dir}")
    file(RELATIVE_PATH pc_up "${CMAKE_INSTALL_PREFIX}/${pc_dir}" "${CMAKE_INSTALL_PREFIX}")
    string(REGEX REPLACE "/$" "" pc_up "${pc_up}")
    set(pc_prefix "\${pcfiledir}/${pc_up}")
endif()
set(pc_libdir "${CMAKE_INSTALL_LIBDIR}")
set(pc_includedir "${CMAKE_INSTALL_INCLUDEDIR}")
set(pc_module_dir "${module_dir}")
foreach(dir pc_libdir pc_includedir pc_module_dir)
    if(NOT IS_ABSOLUTE "${${dir}}")
        set(${dir} "\${prefix}/${${dir}}")
    endif()
endforeach()
configure_file(cmake/tiktokencxx.pc.in tiktokencxx.pc @ONLY)

install(TARGETS tiktokencxx_lib EXPORT tiktokencxxTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(EXPORT tiktokencxxTargets NAMESPACE tiktokencxx:: DESTINATION "${package_dir}")
install(DIRECTORY include/tiktokencxx DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")

if(TIKTOKENCXX_BUILD_MODULE)
    install(TARGETS tiktokencxx_module EXPORT tiktokencxxModuleTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET CXX_MODULES DESTINATION "${module_dir}")
    install(EXPORT tiktokencxxModuleTargets NAMESPACE tiktokencxx::
        DESTINATION "${package_dir}" CXX_MODULES_DIRECTORY cxx-modules)
else()
    install(FILES modules/tiktokencxx.cppm DESTINATION "${module_dir}")
endif()

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/tiktokencxxConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/tiktokencxxConfigVersion.cmake"
    DESTINATION "${package_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/tiktokencxx.pc" DESTINATION "${pc_dir}")
install(FILES tools/pack_special.py DESTINATION "${CMAKE_INSTALL_DATADIR}/tiktokencxx/tools")
install(FILES README.md LICENSE DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES docs/tokenization.md DESTINATION "${CMAKE_INSTALL_DOCDIR}/docs")
install(FILES benchmarks/README.md DESTINATION "${CMAKE_INSTALL_DOCDIR}/benchmarks")
install(FILES tools/download_vocabularies.py tools/pack.py tools/vocabularies.json
    DESTINATION "${CMAKE_INSTALL_DATADIR}/tiktokencxx/tools")
install(FILES THIRD_PARTY_NOTICES.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES licenses/tiktoken-MIT.txt DESTINATION "${CMAKE_INSTALL_DOCDIR}/licenses")
