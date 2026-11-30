# CMake generated Testfile for 
# Source directory: /home/tejaswini/Documents/distri/chubb-c++
# Build directory: /home/tejaswini/Documents/distri/chubb-c++/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(lock_demo "/home/tejaswini/Documents/distri/chubb-c++/build/lock_demo")
set_tests_properties(lock_demo PROPERTIES  _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;15;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(session_demo "/home/tejaswini/Documents/distri/chubb-c++/build/session_demo")
set_tests_properties(session_demo PROPERTIES  _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;16;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(replica_recovery "/usr/bin/python3.12" "/home/tejaswini/Documents/distri/chubb-c++/replica_demo.py" "/home/tejaswini/Documents/distri/chubb-c++/build/chubby_replica")
set_tests_properties(replica_recovery PROPERTIES  RUN_SERIAL "TRUE" TIMEOUT "60" _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;90;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;95;chubby_scenario;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(replica_leases "/usr/bin/python3.12" "/home/tejaswini/Documents/distri/chubb-c++/replica_demo.py" "/home/tejaswini/Documents/distri/chubb-c++/build/chubby_replica" "--leases")
set_tests_properties(replica_leases PROPERTIES  RUN_SERIAL "TRUE" TIMEOUT "60" _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;90;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;96;chubby_scenario;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(replica_files "/usr/bin/python3.12" "/home/tejaswini/Documents/distri/chubb-c++/replica_demo.py" "/home/tejaswini/Documents/distri/chubb-c++/build/chubby_replica" "--files")
set_tests_properties(replica_files PROPERTIES  RUN_SERIAL "TRUE" TIMEOUT "60" _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;90;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;97;chubby_scenario;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(replica_partition "/usr/bin/python3.12" "/home/tejaswini/Documents/distri/chubb-c++/replica_demo.py" "/home/tejaswini/Documents/distri/chubb-c++/build/chubby_replica" "--partition")
set_tests_properties(replica_partition PROPERTIES  RUN_SERIAL "TRUE" TIMEOUT "60" _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;90;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;98;chubby_scenario;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
add_test(replica_fencing "/usr/bin/python3.12" "/home/tejaswini/Documents/distri/chubb-c++/replica_demo.py" "/home/tejaswini/Documents/distri/chubb-c++/build/chubby_replica" "--fencing-writer" "/home/tejaswini/Documents/distri/chubb-c++/build/resource_write")
set_tests_properties(replica_fencing PROPERTIES  RUN_SERIAL "TRUE" TIMEOUT "60" _BACKTRACE_TRIPLES "/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;90;add_test;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;99;chubby_scenario;/home/tejaswini/Documents/distri/chubb-c++/CMakeLists.txt;0;")
