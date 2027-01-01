add_library(ncu_gateway_core STATIC
    Config/vehicle_profile/generic.cpp
    Config/vehicle_profile/default_routes.cpp
    BSW/Communication/canif.cpp
    BSW/Communication/cansm.cpp
    BSW/Communication/com.cpp
    BSW/Communication/database.cpp
    BSW/Communication/dbc.cpp
    BSW/Communication/tunnel.cpp
    BSW/Communication/network.cpp
    BSW/Communication/pdur.cpp
    BSW/Communication/routes.cpp
    Application/gateway_service/gateway_service.cpp
    RTE/scheduler.cpp
    RTE/gateway.cpp)
target_link_libraries(ncu_gateway_core PUBLIC ncu_options)

add_library(ncu_linux_io STATIC Platform/Linux/os/fd.cpp Platform/Linux/os/profile.cpp Platform/Linux/storage/files.cpp)
target_link_libraries(ncu_linux_io PUBLIC ncu_options)
add_library(ncu_device STATIC Platform/Linux/device/input.cpp)
target_link_libraries(ncu_device PUBLIC ncu_linux_io)
add_library(ncu_linux_can STATIC
    Platform/Linux/can/frame_port.cpp
    Platform/Linux/can/matrices.cpp
    Platform/Linux/can/udp.cpp
    Platform/Linux/can/socketcan.cpp
    Platform/Linux/can/text.cpp
    Platform/Linux/can/standalone.cpp)
target_link_libraries(ncu_linux_can PUBLIC ncu_gateway_core ncu_linux_io Threads::Threads)

if(NCU_BUILD_TBOX OR NCU_BUILD_ETHERNET)
    add_library(ncu_diagnostics STATIC
        Config/diagnostics/events.cpp BSW/Diagnostics/dcm.cpp BSW/Diagnostics/dem.cpp)
    target_link_libraries(ncu_diagnostics PUBLIC ncu_options)
    add_library(ncu_security STATIC BSW/Security/csm.cpp BSW/Security/secoc.cpp)
    target_link_libraries(ncu_security PUBLIC ncu_options PRIVATE "${SODIUM_LIBRARY}")
    add_library(ncu_ethernet STATIC
        BSW/Communication/e2e.cpp BSW/Communication/someip.cpp
        BSW/Communication/sd.cpp BSW/Diagnostics/doip.cpp BSW/Diagnostics/relay.cpp)
    target_link_libraries(ncu_ethernet PUBLIC ncu_security ncu_diagnostics)
    add_library(ncu_linux_ethernet STATIC Platform/Linux/ethernet/server.cpp Platform/Linux/ethernet/network.cpp)
    target_link_libraries(ncu_linux_ethernet PUBLIC ncu_ethernet ncu_linux_io)
endif()

if(NOT NCU_BUILD_TBOX)
    return()
endif()

add_library(ncu_persistence STATIC Platform/Linux/storage/writer.cpp)
target_link_libraries(ncu_persistence PUBLIC ncu_linux_io Threads::Threads)
add_library(ncu_bsw STATIC BSW/Storage/nvm.cpp BSW/System/bswm.cpp BSW/System/wdgm.cpp)
target_link_libraries(ncu_bsw PUBLIC ncu_options ncu_diagnostics)

add_library(ncu_application STATIC
    Application/peripheral_service/peripheral_service.cpp
    Application/command_service/command_service.cpp
    Application/ecall_service/ecall_service.cpp
    Application/network_service/network_service.cpp
    Application/ota_service/ota_service.cpp
    Application/platform_service/platform_service.cpp
    Application/vehicle_service/vehicle_event.cpp
    Application/vehicle_service/vehicle_geofence.cpp
    Application/vehicle_service/vehicle_service.cpp)
target_link_libraries(ncu_application PUBLIC ncu_options)

add_library(ncu_rte STATIC RTE/update.cpp RTE/session.cpp RTE/faults.cpp RTE/commands.cpp RTE/events.cpp RTE/queries.cpp RTE/runtime.cpp)
target_link_libraries(ncu_rte PUBLIC ncu_application ncu_bsw ncu_gateway_core ncu_ethernet)

add_library(ncu_linux STATIC
    Platform/Linux/bench/commands.cpp
    Platform/Linux/bench/replay.cpp
    Platform/Linux/can/relay.cpp
    Platform/Linux/can/endpoint.cpp
    Platform/Linux/can/cantp.cpp
    Platform/Linux/communication/client.cpp
    Platform/Linux/communication/drivers.cpp
    Platform/Linux/cloud/identity.cpp
    Platform/Linux/gnss/nmea.cpp
    Platform/Linux/ipc/control.cpp
    Platform/Linux/ipc/controller.cpp
    Platform/Linux/ipc/monitor.cpp
    Platform/Linux/ipc/replies.cpp
    Platform/Linux/modem/manager.cpp
    Platform/Linux/os/fault_log.cpp
    Platform/Linux/os/maintenance.cpp
    Platform/Linux/os/reactor.cpp
    Platform/Linux/os/settings.cpp
    Platform/Linux/os/supervision.cpp
    Platform/Linux/recorder/capture.cpp
    Platform/Linux/recorder/storage.cpp
    Platform/Linux/recorder/incident.cpp
    Platform/Linux/storage/route_store.cpp
    Platform/Linux/storage/checkpoint.cpp
    Platform/Linux/storage/image.cpp)
target_link_libraries(ncu_linux PUBLIC ncu_rte PRIVATE ncu_linux_can ncu_linux_ethernet ncu_persistence
    ZLIB::ZLIB OpenSSL::SSL OpenSSL::Crypto
    Threads::Threads "${SYSTEMD_LIBRARY}")

target_compile_definitions(ncu_linux PUBLIC NCU_WITH_HTTPS=$<BOOL:${NCU_WITH_HTTPS}>)
if(NCU_WITH_HTTPS)
    target_sources(ncu_linux PRIVATE Platform/Linux/cloud/https.cpp)
    target_link_libraries(ncu_linux PRIVATE CURL::libcurl)
endif()
target_compile_definitions(ncu_linux PUBLIC NCU_WITH_MQTTS=$<BOOL:${NCU_WITH_MQTTS}>)
if(NCU_WITH_MQTTS)
    target_sources(ncu_linux PRIVATE Platform/Linux/cloud/mqtt.cpp)
    target_link_libraries(ncu_linux PRIVATE "${MOSQUITTO_LIBRARY}")
endif()
target_compile_definitions(ncu_linux PUBLIC NCU_WITH_BLE=$<BOOL:${NCU_WITH_BLE}>)
if(NCU_WITH_BLE)
    target_sources(ncu_linux PRIVATE Platform/Linux/ble/bluez.cpp Platform/Linux/ble/gatt.cpp)
endif()

add_library(ncu_system STATIC System/ecum.cpp)
target_link_libraries(ncu_system PUBLIC ncu_options PRIVATE ncu_linux)
