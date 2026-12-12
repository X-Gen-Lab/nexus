# Real synchronous GPIO transport; only external pin/clock boundaries mocked.
nexus_google_test(nexus_onewire_test
    SOURCES "${nexus_google_root}/components/buses/onewire_test.cpp"
    LIBRARIES Nexus::DS18B20
)
