# FreeRDP: A Remote Desktop Protocol Implementation
# Native macOS client: the user interface
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Swift needs one of these.
if(NOT CMAKE_GENERATOR MATCHES "Ninja|Xcode")
  message(FATAL_ERROR "WITH_CLIENT_MACOS needs -G Ninja or -G Xcode, ${CMAKE_GENERATOR} cannot build Swift")
endif()
if(CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 14.0)
  message(FATAL_ERROR "WITH_CLIENT_MACOS needs -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 or later")
endif()

enable_language(Swift)

# Converts between the C++ of the backend and the types Swift knows. Objective-C++ is left to the C++
# compiler: enabling it as a language here would break the .mm files in other directories.
add_library(freerdp-macos-bridge STATIC ../Bridge/RDPSession.h ../Bridge/RDPSession.mm)
target_compile_options(freerdp-macos-bridge PRIVATE -fobjc-arc)
target_link_libraries(freerdp-macos-bridge PUBLIC freerdp-macos-backend "-framework AppKit" "-framework Carbon")

set(ICON ${PROJECT_SOURCE_DIR}/../../resources/FreeRDP_OSX.icns)
set(RESOURCES ${ICON} ${CMAKE_CURRENT_SOURCE_DIR}/krb5.conf)

# Everything except for the start, which the test of the user interface replaces
set(SOURCES
    AppDelegate.swift
    Controllers/ClipboardController.swift
    Controllers/DesktopWindowController.swift
    Controllers/RemoteWindow.swift
    Controllers/RemoteWindowController.swift
    Controllers/SessionController.swift
    MainMenu.swift
    Models/ConnectionSettings.swift
    Models/ConnectionStore.swift
    Models/KeyboardLayout.swift
    Models/ProgramIcon.swift
    Models/SessionModel.swift
    Views/BackdropView.swift
    Views/ConnectionForm.swift
    Views/DesktopView.swift
    Views/RemoteView.swift
    Views/RemoteWindowView.swift
    Views/SessionProgress.swift
)

function(use_bridge target)
  target_compile_options(
    ${target} PRIVATE "$<$<COMPILE_LANGUAGE:Swift>:SHELL:-import-objc-header ${PROJECT_SOURCE_DIR}/Bridge/RDPSession.h>"
  )
  target_link_libraries(${target} PRIVATE freerdp-macos-bridge)
  set_target_properties(${target} PROPERTIES Swift_LANGUAGE_VERSION 6 INTERPROCEDURAL_OPTIMIZATION OFF)
endfunction()

add_executable(freerdp-macos-app MACOSX_BUNDLE main.swift ${SOURCES})
use_bridge(freerdp-macos-app)
set_target_properties(
  freerdp-macos-app
  PROPERTIES OUTPUT_NAME FreeRDP
             FOLDER "Client/macOS"
             MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
             MACOSX_BUNDLE_BUNDLE_NAME FreeRDP
             MACOSX_BUNDLE_GUI_IDENTIFIER com.freerdp.macos
             MACOSX_BUNDLE_ICON_FILE FreeRDP_OSX.icns
             MACOSX_BUNDLE_SHORT_VERSION_STRING ${FREERDP_VERSION}
             MACOSX_BUNDLE_BUNDLE_VERSION ${FREERDP_VERSION}
)
# MACOSX_PACKAGE_LOCATION does nothing in a Swift target with Ninja: no target depends on the copies.
set_property(TARGET freerdp-macos-app APPEND PROPERTY LINK_DEPENDS ${RESOURCES})
add_custom_command(
  TARGET freerdp-macos-app POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:freerdp-macos-app>/Resources
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RESOURCES}
          $<TARGET_BUNDLE_CONTENT_DIR:freerdp-macos-app>/Resources
  VERBATIM
)
install(TARGETS freerdp-macos-app BUNDLE DESTINATION . COMPONENT client)

if(BUILD_TESTING_INTERNAL OR BUILD_TESTING)
  add_executable(TestMacModels ../test/Models/main.swift ${SOURCES})
  use_bridge(TestMacModels)
  add_test(NAME TestMacModels COMMAND TestMacModels)
  set_property(TARGET TestMacModels PROPERTY FOLDER "Client/Test")
endif()

# Shows windows for some seconds and needs the server, so it is not one of the automatic tests:
#   TestMacRemoteApp <RailTestServer> <certificate.pem> <key.pem> gfx|legacy
if(BUILD_TESTING AND WITH_SERVER)
  add_executable(TestMacRemoteApp ../test/RemoteApp/main.swift ${SOURCES})
  use_bridge(TestMacRemoteApp)
  add_dependencies(TestMacRemoteApp RailTestServer)
  set_property(TARGET TestMacRemoteApp PROPERTY FOLDER "Client/Test")
endif()
