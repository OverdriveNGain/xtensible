add_executable(DashboardCoreTest DashboardCoreTest.cpp)

target_include_directories(DashboardCoreTest PRIVATE
  ${REPO_ROOT}/src
)

target_link_libraries(DashboardCoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(DashboardCoreTest)
