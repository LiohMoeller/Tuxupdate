cmake_minimum_required(VERSION 3.24)
project(tuxphone-update VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Qml Quick DBus)
qt_standard_project_setup()
find_program(LRELEASE_EXECUTABLE NAMES lrelease lrelease6 PATHS /usr/lib/qt6/bin REQUIRED)
set(TS_FILES
    translations/tuxphone-update_de.ts
    translations/tuxphone-update_en.ts
    translations/tuxphone-update_fr.ts
    translations/tuxphone-update_it.ts
    translations/tuxphone-update_es.ts
    translations/tuxphone-update_nl.ts
    translations/tuxphone-update_pt_BR.ts
    translations/tuxphone-update_ja.ts)
set(QM_FILES)
foreach(TS_FILE IN LISTS TS_FILES)
    get_filename_component(TS_NAME "${TS_FILE}" NAME_WE)
    set(QM_FILE "${CMAKE_CURRENT_BINARY_DIR}/${TS_NAME}.qm")
    add_custom_command(OUTPUT "${QM_FILE}"
        COMMAND "${LRELEASE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${TS_FILE}" -qm "${QM_FILE}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${TS_FILE}" VERBATIM)
    list(APPEND QM_FILES "${QM_FILE}")
endforeach()
add_custom_target(tuxphone-update-translations ALL DEPENDS ${QM_FILES})
qt_add_executable(tuxphone-update src/main.cpp src/sleepguard.cpp src/sleepguard.h src/updatebackend.cpp src/updatebackend.h)
set_source_files_properties(qml/Main.qml PROPERTIES QT_RESOURCE_ALIAS Main.qml)
qt_add_qml_module(tuxphone-update URI Tuxphone.Update VERSION 1.0 RESOURCE_PREFIX /qt/qml QML_FILES qml/Main.qml)
add_dependencies(tuxphone-update tuxphone-update-translations)
target_link_libraries(tuxphone-update PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::DBus)
install(TARGETS tuxphone-update RUNTIME DESTINATION bin)
install(FILES data/ch.spacefun.tuxphone-update.desktop DESTINATION share/applications)
install(FILES data/ch.spacefun.tuxphone-update.metainfo.xml DESTINATION share/metainfo)
install(FILES data/ch.spacefun.tuxphone-update.svg DESTINATION share/icons/hicolor/scalable/apps)
install(FILES data/tuxphone-update-check.service data/tuxphone-update-check.timer DESTINATION lib/systemd/user)
install(FILES ${QM_FILES} DESTINATION share/tuxphone-update/translations)
install(DIRECTORY data/release-notes/ DESTINATION share/tuxphone-update/release-notes)
