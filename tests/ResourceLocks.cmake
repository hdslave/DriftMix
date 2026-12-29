# These receivers bind fixed loopback ports. Both executables register the same cases.
foreach(test IN LISTS tests_app_TESTS tests_driftmix_TESTS)
    if(test MATCHES "DriftNet (route follows Utility|sends every flow|sends repair packets|adds repair packets)")
        set_tests_properties("${test}" PROPERTIES RESOURCE_LOCK driftnet_ports)
    endif()
endforeach()

# Linux accounts for shared mapped pages proportionally in smaps. Other tests loading
# the same fixture can change Locked while a process compares it to resident bytes.
foreach(test IN LISTS tests_plugin_TESTS)
    if(test MATCHES "a library loaded after the app locked|library loader: with the app's memory locked|plugin registry: a binary opened to be locked|LV2 locks its library")
        set_tests_properties("${test}" PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()
