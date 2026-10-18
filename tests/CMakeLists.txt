# ==============================================================================
# Zefite OS - Automated Host Test Suites (Tier 1 CTest)
# Modular Test Subsystems
# ==============================================================================

enable_testing()

add_subdirectory(unit)
add_subdirectory(integration)
add_subdirectory(stress)
