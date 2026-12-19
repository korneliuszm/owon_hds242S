idf_component_register(SRCS "main.c" "ota.c" "diag.c" INCLUDE_DIRS "."
                       PRIV_REQUIRES app_update bt esp_app_format esp_driver_gpio esp_driver_uart esp_pm
                                     esp_system esp_timer heap mbedtls nvs_flash)
# Rollback test image only: idf.py -B build-fail -DSELFTEST_FAIL=1 build (docs/bridge-ota.md)
if(SELFTEST_FAIL)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE SELFTEST_FAIL)
endif()
# The 921600 experiment: idf.py -DLINK_BAUD=921600 build (docs/bridge-ota.md)
if(LINK_BAUD)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE LINK_BAUD=${LINK_BAUD})
endif()
