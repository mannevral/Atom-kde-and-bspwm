cmake_minimum_required(VERSION 3.20)
project(atom-kwin-effect LANGUAGES CXX)

set(KF6_MIN_VERSION "6.0.0")
find_package(ECM ${KF6_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets)
find_package(KF6CoreAddons REQUIRED)
find_package(KWin REQUIRED COMPONENTS kwin)

set(BUILD_SHARED_LIBS ON)
kcoreaddons_add_plugin(atomkwin
    SOURCES atom_kwin_effect.cpp
    INSTALL_NAMESPACE "kwin/effects/plugins"
)

# KWin derives the plugin ID from the library filename. Keep it aligned with
# KPlugin.Id in metadata.json and the atom-kde effect config key.
set_target_properties(atomkwin PROPERTIES OUTPUT_NAME "atom-kde")

target_compile_features(atomkwin PRIVATE cxx_std_20)
target_include_directories(atomkwin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
)
target_link_libraries(atomkwin PRIVATE
    KWin::kwin
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    KF6::CoreAddons
)
