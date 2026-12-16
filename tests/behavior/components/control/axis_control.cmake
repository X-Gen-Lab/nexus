# Axis contracts execute the production C component without hardware models.
# Author: Nexus Team
nexus_google_test(nexus_axis_control_test
    SOURCES
        "${nexus_google_root}/components/control/axis_control_test.cpp"
        "${nexus_google_root}/components/control/axis_boundaries_test.cpp"
    LIBRARIES Nexus::AxisControl
)
