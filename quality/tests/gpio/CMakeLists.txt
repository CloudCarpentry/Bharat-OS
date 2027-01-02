cmake_minimum_required(VERSION 3.20)
project(bharatos_gpio_host_tests C)

set(BH_GPIO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/drivers/bus/gpio)
set(BH_GPIO_INCLUDES
    ${BH_GPIO_ROOT}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/drivers/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../interface/include
)

# Production sources compiled as freestanding objects with strict warnings.
add_library(bh_gpio_production OBJECT
    ${BH_GPIO_ROOT}/gpio_core.c
    ${BH_GPIO_ROOT}/gpio_event.c
    ${BH_GPIO_ROOT}/gpio_debounce.c
    ${BH_GPIO_ROOT}/pinctrl_core.c
    ${BH_GPIO_ROOT}/gpio_virtual.c
)
target_include_directories(bh_gpio_production PRIVATE ${BH_GPIO_INCLUDES})
target_compile_options(bh_gpio_production PRIVATE
    -std=c11 -ffreestanding -fno-builtin
    -Wall -Wextra -Werror -Werror=implicit-function-declaration
)

add_executable(test_gpio_framework
    test_gpio_framework.c
    host_driver_stubs.c
    $<TARGET_OBJECTS:bh_gpio_production>
)
target_include_directories(test_gpio_framework PRIVATE ${BH_GPIO_INCLUDES})
target_compile_options(test_gpio_framework PRIVATE -Wall -Wextra -Werror)

add_executable(gpio_button_led_demo
    gpio_button_led_demo.c
    host_driver_stubs.c
    $<TARGET_OBJECTS:bh_gpio_production>
)
target_include_directories(gpio_button_led_demo PRIVATE ${BH_GPIO_INCLUDES})
target_compile_options(gpio_button_led_demo PRIVATE -Wall -Wextra -Werror)

# Feature-disabled build: GPIO core only, no events/debounce/virtual.
add_executable(test_gpio_core_only
    test_gpio_core_only.c
    host_driver_stubs.c
    ${BH_GPIO_ROOT}/gpio_core.c
)
target_include_directories(test_gpio_core_only PRIVATE ${BH_GPIO_INCLUDES})
target_compile_options(test_gpio_core_only PRIVATE
    -std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror
)

enable_testing()
add_test(NAME host_gpio_framework COMMAND test_gpio_framework)
add_test(NAME host_gpio_button_led_demo COMMAND gpio_button_led_demo)
add_test(NAME host_gpio_core_only COMMAND test_gpio_core_only)
