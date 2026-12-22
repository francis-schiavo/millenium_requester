add_library(mr_scripting STATIC src/script.cpp src/script_detail.h src/host_guard.h src/api_run.cpp
    src/api_req_res.cpp src/api_vars.cpp src/api_internal.h
    src/api_crypto.cpp src/prelude.cpp src/digest.cpp include/mr/scripting/digest.h)
target_include_directories(mr_scripting PUBLIC include)
target_link_libraries(mr_scripting PUBLIC mr_core PRIVATE qjs)
mr_target_defaults(mr_scripting)
