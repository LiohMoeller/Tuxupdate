cmake_minimum_required(VERSION 3.24)
project(tuxupdate VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Qml Quick DBus)
qt_standard_project_setup()
find_program(LRELEASE_EXECUTABLE NAMES lrelease lrelease6 PATHS /usr/lib/qt6/bin REQUIRED)
set(TS_FILES
    translations/tuxupdate_de.ts
    translations/tuxupdate_en.ts
    translations/tuxupdate_fr.ts
    translations/tuxupdate_it.ts
    translations/tuxupdate_es.ts
    translations/tuxupdate_nl.ts
    translations/tuxupdate_pt_BR.ts
    translations/tuxupdate_ja.ts)
set(QM_FILES)
foreach(TS_FILE IN LISTS TS_FILES)
    get_filename_component(TS_NAME "${TS_FILE}" NAME_WE)
    set(QM_FILE "${CMAKE_CURRENT_BINARY_DIR}/${TS_NAME}.qm")
    add_custom_command(OUTPUT "${QM_FILE}"
        COMMAND "${LRELEASE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${TS_FILE}" -qm "${QM_FILE}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${TS_FILE}" VERBATIM)
    list(APPEND QM_FILES "${QM_FILE}")
endforeach()
add_custom_target(tuxupdate-translations ALL DEPENDS ${QM_FILES})
qt_add_executable(tuxupdate src/main.cpp src/sleepguard.cpp src/sleepguard.h src/updatebackend.cpp src/updatebackend.h)
set_source_files_properties(qml/Main.qml PROPERTIES QT_RESOURCE_ALIAS Main.qml)
qt_add_qml_module(tuxupdate URI Tuxupdate VERSION 1.0 RESOURCE_PREFIX /qt/qml QML_FILES qml/Main.qml)
add_dependencies(tuxupdate tuxupdate-translations)
target_link_libraries(tuxupdate PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::DBus)
install(TARGETS tuxupdate RUNTIME DESTINATION bin)
install(FILES data/ch.spacefun.tuxupdate.desktop DESTINATION share/applications)
install(FILES data/ch.spacefun.tuxupdate.metainfo.xml DESTINATION share/metainfo)
install(FILES data/ch.spacefun.tuxupdate.svg DESTINATION share/icons/hicolor/scalable/apps)
install(FILES data/tuxupdate-check.service data/tuxupdate-check.timer data/tuxupdate-retry.service data/tuxupdate-retry.timer DESTINATION lib/systemd/user)
install(FILES ${QM_FILES} DESTINATION share/tuxupdate/translations)
install(DIRECTORY data/release-notes/ DESTINATION share/tuxupdate/release-notes)

add_executable(monitor-test EXCLUDE_FROM_ALL tests/monitor.cpp src/updatebackend.cpp src/sleepguard.cpp)
target_include_directories(monitor-test PRIVATE src)
target_link_libraries(monitor-test PRIVATE Qt6::Core Qt6::DBus)

install(FILES ota/provider.py DESTINATION lib/tuxupdate)
install(FILES ota/tuxupdate-provider.socket ota/tuxupdate-provider@.service DESTINATION lib/systemd/system)
install(FILES ota/tuxupdate-clean.service ota/tuxupdate-clean.timer DESTINATION lib/systemd/user)
