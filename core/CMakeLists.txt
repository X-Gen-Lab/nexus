include("${CMAKE_CURRENT_LIST_DIR}/../cmake/SharedSources.cmake")
# Public value types carry ABI requirements without bringing in a provider.
add_library(nexus_core_types INTERFACE)
target_include_directories(
    nexus_core_types
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(nexus_core_types INTERFACE nexus_abi_options)
add_library(Nexus::CoreTypes ALIAS nexus_core_types)

# The aggregate is opt-in. Individual contracts have no link back to it.
add_library(nexus_core INTERFACE)
add_library(Nexus::Core ALIAS nexus_core)

function(nexus_core_unit name alias source)
    add_library(nexus_core_${name} STATIC EXCLUDE_FROM_ALL "${source}")
    target_link_libraries(
        nexus_core_${name}
        PUBLIC Nexus::CoreTypes ${ARGN}
        PRIVATE nexus_build_options nexus_owned_warnings
    )
    add_library(Nexus::${alias} ALIAS nexus_core_${name})
    target_link_libraries(nexus_core INTERFACE nexus_core_${name})
endfunction()

nexus_core_unit(time CoreTime ${nx_core_time_sources})
nexus_core_unit(request CoreRequest ${nx_core_request_sources})
nexus_core_unit(memory_region MemoryRegion ${nx_core_memory_region_sources})
nexus_core_unit(stack_observation StackObservation src/stack_observation.c)
nexus_core_unit(request_observer RequestObserver
    src/request_observer.c Nexus::CoreRequest
)
nexus_core_unit(fault CoreFault src/fault.c)
nexus_core_unit(silicon Silicon src/silicon.c)
nexus_core_unit(lifecycle Lifecycle ${nx_core_lifecycle_sources})
nexus_core_unit(platform_lifecycle PlatformLifecycle src/platform_lifecycle.c)
