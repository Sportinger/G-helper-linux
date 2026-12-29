cmake_minimum_required(VERSION 3.16)

project(g-helper-linux VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Find Qt6 packages
find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Qml
    Quick
    QuickControls2
    DBus
    Widgets
)

qt_standard_project_setup()

# Source files
set(SOURCES
    src/main.cpp
    src/core/Settings.cpp
    src/core/PowerSupply.cpp
    src/core/DesktopEntries.cpp
    src/core/SingleInstance.cpp
    src/dbus/DBusWatcher.cpp
    src/dbus/AsusdClient.cpp
    src/dbus/SuperGfxClient.cpp
    src/controllers/ModeController.cpp
    src/controllers/GpuController.cpp
    src/controllers/BatteryController.cpp
    src/controllers/AuraController.cpp
    src/controllers/SystemMonitor.cpp
    src/controllers/SlashController.cpp
    src/controllers/GpuAppManager.cpp
    src/tray/TrayManager.cpp
)

set(HEADERS
    src/core/Settings.h
    src/core/PowerSupply.h
    src/core/DesktopEntries.h
    src/core/SingleInstance.h
    src/core/Notifications.h
    src/dbus/DBusTypes.h
    src/dbus/DBusWatcher.h
    src/dbus/AsusdClient.h
    src/dbus/SuperGfxClient.h
    src/controllers/ModeController.h
    src/controllers/GpuController.h
    src/controllers/BatteryController.h
    src/controllers/AuraController.h
    src/controllers/SystemMonitor.h
    src/controllers/SlashController.h
    src/controllers/GpuAppManager.h
    src/tray/TrayManager.h
)

# Resources
qt_add_resources(RESOURCES resources/resources.qrc)

# Executable
qt_add_executable(${PROJECT_NAME}
    ${SOURCES}
    ${HEADERS}
    ${RESOURCES}
)

# Mark Theme.qml as a singleton
set_source_files_properties(qml/theme/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

# QML module
qt_add_qml_module(${PROJECT_NAME}
    URI GHelperLinux
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/theme/Theme.qml
        qml/components/IconButton.qml
        qml/components/BlueSlider.qml
        qml/components/Card.qml
        qml/components/DarkCheckBox.qml
        qml/components/DarkCombo.qml
        qml/components/DarkSwitch.qml
        qml/components/FanCurveCanvas.qml
        qml/components/FlatButton.qml
        qml/components/ModeTile.qml
        qml/components/PresetBar.qml
        qml/components/SectionHeader.qml
        qml/components/Toast.qml
        qml/dialogs/TuningWindow.qml
        qml/dialogs/AboutDialog.qml
    SOURCES
        ${SOURCES}
        ${HEADERS}
)

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::DBus
    Qt6::Widgets
)

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dbus
    ${CMAKE_CURRENT_SOURCE_DIR}/src/controllers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tray
)

# Install
install(TARGETS ${PROJECT_NAME}
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES desktop/g-helper-linux.desktop
    DESTINATION share/applications
)

install(FILES desktop/g-helper-linux.svg
    DESTINATION share/icons/hicolor/scalable/apps
)

install(DIRECTORY desktop/gnome-extension/
    DESTINATION share/gnome-shell/extensions
)

# Tests (never touch the hardware: they use a private bus and a mock of asusd)
include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    set(MODE_SOURCES
        src/controllers/ModeController.cpp src/controllers/ModeController.h
        src/dbus/AsusdClient.cpp src/dbus/AsusdClient.h
        src/core/PowerSupply.cpp src/core/DesktopEntries.cpp
    )
    foreach(test tst_core tst_modes)
        qt_add_executable(${test} tests/${test}.cpp ${MODE_SOURCES})
        target_include_directories(${test} PRIVATE src src/core src/dbus src/controllers)
        target_link_libraries(${test} PRIVATE Qt6::Core Qt6::Gui Qt6::DBus Qt6::Test)
    endforeach()
    qt_add_executable(tst_gpuapps tests/tst_gpuapps.cpp
        src/controllers/GpuAppManager.cpp src/controllers/GpuAppManager.h
        src/controllers/SystemMonitor.cpp src/controllers/SystemMonitor.h
        src/core/PowerSupply.cpp src/core/DesktopEntries.cpp
    )
    target_include_directories(tst_gpuapps PRIVATE src src/core src/controllers)
    target_link_libraries(tst_gpuapps PRIVATE Qt6::Core Qt6::Gui Qt6::DBus Qt6::Test)
    target_compile_definitions(tst_modes PRIVATE MOCK_ASUSD="${CMAKE_CURRENT_SOURCE_DIR}/tests/mock_asusd.py")

    set(private_bus ${CMAKE_CURRENT_SOURCE_DIR}/tests/private_bus.sh)
    add_test(NAME core COMMAND tst_core)
    add_test(NAME gpuapps COMMAND tst_gpuapps)
    foreach(part 1 2 3 4)
        add_test(NAME modes_${part} COMMAND ${private_bus} $<TARGET_FILE:tst_modes>)
        set_tests_properties(modes_${part} PROPERTIES ENVIRONMENT SHARD=${part}/4 TIMEOUT 120)
    endforeach()
    add_test(NAME single_instance COMMAND ${private_bus} ${CMAKE_CURRENT_SOURCE_DIR}/tests/single_instance.sh $<TARGET_FILE:${PROJECT_NAME}>)
    set_tests_properties(core gpuapps single_instance PROPERTIES TIMEOUT 120)
endif()
