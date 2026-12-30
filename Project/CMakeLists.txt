add_library(ncu_config STATIC
    Config/diagnostics/events.cpp
    Config/vehicle_profile/generic.cpp)
target_link_libraries(ncu_config PUBLIC ncu_options)

add_library(ncu_bsw STATIC
    BSW/Communication/canif.cpp
    BSW/Communication/e2e.cpp
    BSW/Communication/someip.cpp
    BSW/Communication/sd.cpp
    BSW/Communication/cansm.cpp
    BSW/Communication/com.cpp
    BSW/Communication/database.cpp
    BSW/Communication/pdur.cpp
    BSW/Diagnostics/dcm.cpp
    BSW/Diagnostics/doip.cpp
    BSW/Diagnostics/dem.cpp
    BSW/Security/csm.cpp
    BSW/Security/secoc.cpp
    BSW/Storage/nvm.cpp
    BSW/System/bswm.cpp
    BSW/System/wdgm.cpp)
target_link_libraries(ncu_bsw PUBLIC ncu_options PRIVATE ncu_config "${SODIUM_LIBRARY}")

add_library(ncu_application STATIC
    Application/peripheral_service/peripheral_service.cpp
    Application/command_service/command_service.cpp
    Application/ecall_service/ecall_service.cpp
    Application/gateway_service/gateway_service.cpp
    Application/network_service/network_service.cpp
    Application/ota_service/ota_service.cpp
    Application/platform_service/platform_service.cpp
    Application/vehicle_service/vehicle_geofence.cpp
    Application/vehicle_service/vehicle_service.cpp)
target_link_libraries(ncu_application PUBLIC ncu_options)

add_library(ncu_rte STATIC RTE/commands.cpp RTE/events.cpp RTE/queries.cpp RTE/runtime.cpp)
target_link_libraries(ncu_rte PUBLIC ncu_application ncu_bsw)

add_library(ncu_linux STATIC
    Platform/Linux/bench/commands.cpp
    Platform/Linux/bench/replay.cpp
    Platform/Linux/ble/bluez.cpp
    Platform/Linux/ble/gatt.cpp
    Platform/Linux/can/socketcan.cpp
    Platform/Linux/can/cantp.cpp
    Platform/Linux/communication/client.cpp
    Platform/Linux/cloud/https.cpp
    Platform/Linux/cloud/identity.cpp
    Platform/Linux/cloud/mqtt.cpp
    Platform/Linux/gnss/nmea.cpp
    Platform/Linux/ethernet/server.cpp
    Platform/Linux/ethernet/network.cpp
    Platform/Linux/ipc/controller.cpp
    Platform/Linux/modem/manager.cpp
    Platform/Linux/os/fd.cpp
    Platform/Linux/os/fault_log.cpp
    Platform/Linux/os/reactor.cpp
    Platform/Linux/os/settings.cpp
    Platform/Linux/os/supervision.cpp
    Platform/Linux/recorder/capture.cpp
    Platform/Linux/recorder/storage.cpp
    Platform/Linux/recorder/incident.cpp
    Platform/Linux/storage/checkpoint.cpp
    Platform/Linux/storage/files.cpp
    Platform/Linux/storage/image.cpp)
target_link_libraries(ncu_linux PUBLIC ncu_rte PRIVATE ZLIB::ZLIB CURL::libcurl OpenSSL::SSL OpenSSL::Crypto
    "${MOSQUITTO_LIBRARY}" Threads::Threads "${SYSTEMD_LIBRARY}")

add_library(ncu_system STATIC System/ecum.cpp)
target_link_libraries(ncu_system PUBLIC ncu_options PRIVATE ncu_linux)
