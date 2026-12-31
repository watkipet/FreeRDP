# FreeRDP: A Remote Desktop Protocol Implementation
# Native macOS client: the backend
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

# The connection: C++ without any user interface.
add_library(
  freerdp-macos-backend STATIC
  Clipboard.cpp
  Clipboard.hpp
  DisplayControl.cpp
  DisplayControl.hpp
  Frame.cpp
  Frame.hpp
  FrameRing.cpp
  FrameRing.hpp
  Keyboard.cpp
  Keyboard.hpp
  LocalMove.cpp
  LocalMove.hpp
  MacRailWindowSystem.cpp
  MacRailWindowSystem.hpp
  Region.hpp
  ScreenLayout.cpp
  ScreenLayout.hpp
  Session.cpp
  Session.hpp
  SessionObserver.hpp
  Types.hpp
)
target_link_libraries(
  freerdp-macos-backend PUBLIC freerdp-client-rail freerdp-client freerdp winpr "-framework IOSurface"
                               "-framework CoreFoundation"
)
set_target_properties(freerdp-macos-backend PROPERTIES FOLDER "Client/macOS")
