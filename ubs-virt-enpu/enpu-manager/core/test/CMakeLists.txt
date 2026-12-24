# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Mulan PSL v2.
foreach(name allocation_registry config_manager enpu_config swap_order shm_recovery)
    add_executable(${name}_test ${name}_test.c)
    target_link_libraries(${name}_test PRIVATE enpu_manager c_sec)
    target_compile_options(${name}_test PRIVATE -Wall -Wextra -UNDEBUG)
    add_test(NAME ${name}_test COMMAND ${name}_test)
endforeach()
target_link_libraries(shm_recovery_test PRIVATE dl pthread rt)
target_link_libraries(enpu_config_test PRIVATE pthread)
