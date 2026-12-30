# CMake generated Testfile for 
# Source directory: C:/Users/Aubrey/src/musync
# Build directory: C:/Users/Aubrey/src/musync/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
if(CTEST_CONFIGURATION_TYPE MATCHES "^([Dd][Ee][Bb][Uu][Gg])$")
  add_test([=[CoreTests]=] "C:/Users/Aubrey/src/musync/build/Debug/musync_tests.exe")
  set_tests_properties([=[CoreTests]=] PROPERTIES  _BACKTRACE_TRIPLES "C:/Users/Aubrey/src/musync/CMakeLists.txt;124;add_test;C:/Users/Aubrey/src/musync/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ee][Aa][Ss][Ee])$")
  add_test([=[CoreTests]=] "C:/Users/Aubrey/src/musync/build/Release/musync_tests.exe")
  set_tests_properties([=[CoreTests]=] PROPERTIES  _BACKTRACE_TRIPLES "C:/Users/Aubrey/src/musync/CMakeLists.txt;124;add_test;C:/Users/Aubrey/src/musync/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Mm][Ii][Nn][Ss][Ii][Zz][Ee][Rr][Ee][Ll])$")
  add_test([=[CoreTests]=] "C:/Users/Aubrey/src/musync/build/MinSizeRel/musync_tests.exe")
  set_tests_properties([=[CoreTests]=] PROPERTIES  _BACKTRACE_TRIPLES "C:/Users/Aubrey/src/musync/CMakeLists.txt;124;add_test;C:/Users/Aubrey/src/musync/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ww][Ii][Tt][Hh][Dd][Ee][Bb][Ii][Nn][Ff][Oo])$")
  add_test([=[CoreTests]=] "C:/Users/Aubrey/src/musync/build/RelWithDebInfo/musync_tests.exe")
  set_tests_properties([=[CoreTests]=] PROPERTIES  _BACKTRACE_TRIPLES "C:/Users/Aubrey/src/musync/CMakeLists.txt;124;add_test;C:/Users/Aubrey/src/musync/CMakeLists.txt;0;")
else()
  add_test([=[CoreTests]=] NOT_AVAILABLE)
endif()
