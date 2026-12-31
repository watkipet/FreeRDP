# FreeRDP: A Remote Desktop Protocol Implementation
# RemoteApp logic shared by the clients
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

project(freerdp-client-rail LANGUAGES CXX)

include(ProjectCXXStandard)
include(CXXCompilerFlags)

# No windowing system in here: a client implements RailWindowSystem for its own.
add_library(
  ${PROJECT_NAME} STATIC
  rail_window.cpp
  rail_window.h
  RailController.cpp
  RailController.hpp
  RailIconCache.cpp
  RailIconCache.hpp
  RailWindowSystem.hpp
)
target_link_libraries(${PROJECT_NAME} PUBLIC freerdp-client freerdp winpr)
set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "Client/Common")

if(BUILD_TESTING_INTERNAL OR BUILD_TESTING)
  add_subdirectory(test)
endif()
