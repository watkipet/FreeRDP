foreach(test TestClientRailWindow TestClientRailController)
  add_executable(${test} ${test}.cpp)
  target_link_libraries(${test} PRIVATE freerdp-client-rail)
  add_test(NAME ${test} COMMAND ${test})
  set_property(TARGET ${test} PROPERTY FOLDER "Client/Test")
endforeach()

# To try a client out by hand, see the comment in the file
if(WITH_SERVER)
  add_executable(RailTestServer RailTestServer.cpp)
  target_link_libraries(RailTestServer PRIVATE freerdp-server freerdp winpr)
  set_property(TARGET RailTestServer PROPERTY FOLDER "Client/Test")
endif()
