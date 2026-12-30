add_library(mr_app_cli STATIC cli.cpp)
target_include_directories(mr_app_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(mr_app_cli PRIVATE MR_APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(mr_app_cli PUBLIC mr_ui)
mr_target_defaults(mr_app_cli)

add_executable(millenium_requester main.cpp)
if(WIN32)
    target_sources(millenium_requester PRIVATE millenium_requester.rc)
endif()
target_link_libraries(millenium_requester PRIVATE mr_app_cli mr_mcp)
set_target_properties(millenium_requester PROPERTIES WIN32_EXECUTABLE ON)
mr_target_defaults(millenium_requester)

# Install layout (component "app"; fetched dependencies install nothing into packages):
# - Windows: everything flat in the prefix, next to the .exe (windeployqt adds Qt there).
# - Elsewhere: bin/, share/doc/millenium-requester/ (notices, licences), share/applications/,
#   share/icons/ (the AppImage and tar.gz layout). The About box looks in both places.
include(GNUInstallDirs)
if(WIN32)
    set(MR_INSTALL_BINDIR .)
    set(MR_INSTALL_DOCDIR .)
else()
    set(MR_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
    set(MR_INSTALL_DOCDIR ${CMAKE_INSTALL_DATADIR}/doc/millenium-requester)
endif()
install(TARGETS millenium_requester RUNTIME DESTINATION ${MR_INSTALL_BINDIR} COMPONENT app)
install(FILES ${PROJECT_SOURCE_DIR}/LICENSE DESTINATION ${MR_INSTALL_DOCDIR} RENAME LICENSE.txt
        COMPONENT app)
install(FILES ${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt DESTINATION ${MR_INSTALL_DOCDIR}
        COMPONENT app)
install(DIRECTORY ${PROJECT_SOURCE_DIR}/packaging/licenses DESTINATION ${MR_INSTALL_DOCDIR}
        COMPONENT app)
if(NOT WIN32 AND NOT APPLE)
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/millenium-requester.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications COMPONENT app)
    foreach(size 16 24 32 48 64 128 256 512)
        install(FILES ${PROJECT_SOURCE_DIR}/packaging/icons/png/millenium-requester-${size}.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
                RENAME millenium-requester.png COMPONENT app)
    endforeach()
endif()
