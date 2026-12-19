# The `hosted` module: ESP-Hosted co-processor version and firmware update
# (see hosted_module.c). build.sh passes this file to make.py as
# USER_C_MODULE. The module compiles to nothing unless esp_hosted is enabled
# (the C6_WIFI board variant).
add_library(usermod_hosted INTERFACE)
target_sources(usermod_hosted INTERFACE ${CMAKE_CURRENT_LIST_DIR}/hosted_module.c)
target_link_libraries(usermod INTERFACE usermod_hosted)
