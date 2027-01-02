option(BH_STORAGE_ENABLE_FAT32 "Build the read-only FAT32 filesystem engine" ON)
option(BH_STORAGE_ENABLE_FAT32_WRITE "Enable FAT32 write support (default off)" OFF)
option(BH_STORAGE_ENABLE_FAT32_CHECK "Build the bounded FAT32 integrity checker" ON)
option(BH_STORAGE_ENABLE_SD "Build the portable SD card protocol, adapter and virtual card" ON)
option(BH_STORAGE_ENABLE_FLASH "Build the generic flash storage adapter and virtual NOR backend" ON)

set(BHARAT_STORAGE_SOURCES
    block/block.c
    cache/cache.c
    profile.c
    partition/partition.c
    volume/volume.c
    fs/adapter.c
    fs/ramfs/ramfs.c
    fs/blob/blob_backend.c
    persistent/health.c
    persistent/durability.c
    persistent/event_log.c
    persistent/config_store.c
    persistent/rollback.c
)
if(BH_STORAGE_ENABLE_FLASH)
    list(APPEND BHARAT_STORAGE_SOURCES fs/flash/flash_adapter.c fs/flash/virt_nor.c)
    set(BH_STORAGE_ENABLE_FLASH_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_FLASH_VALUE 0)
endif()
if(BH_STORAGE_ENABLE_FAT32)
    list(APPEND BHARAT_STORAGE_SOURCES fs/fat32/fat32.c)
    set(BH_STORAGE_ENABLE_FAT32_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_FAT32_VALUE 0)
endif()
if(BH_STORAGE_ENABLE_FAT32 AND BH_STORAGE_ENABLE_FAT32_CHECK)
    list(APPEND BHARAT_STORAGE_SOURCES fs/fat32/fat32_check.c)
    set(BH_STORAGE_ENABLE_FAT32_CHECK_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_FAT32_CHECK_VALUE 0)
endif()
if(BH_STORAGE_ENABLE_FAT32 AND BH_STORAGE_ENABLE_FAT32_WRITE)
    set(BH_STORAGE_ENABLE_FAT32_WRITE_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_FAT32_WRITE_VALUE 0)
endif()
if(BH_STORAGE_ENABLE_SD)
    list(APPEND BHARAT_STORAGE_SOURCES sd/sd_protocol.c sd/sd_block.c sd/sd_virtual.c)
    set(BH_STORAGE_ENABLE_SD_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_SD_VALUE 0)
endif()


add_library(bharat_stacks_storage STATIC ${BHARAT_STORAGE_SOURCES})
target_compile_definitions(bharat_stacks_storage PUBLIC
    BH_STORAGE_ENABLE_FAT32=${BH_STORAGE_ENABLE_FAT32_VALUE}
    BH_STORAGE_ENABLE_FAT32_WRITE=${BH_STORAGE_ENABLE_FAT32_WRITE_VALUE}
    BH_FAT32_ENABLE_WRITE=${BH_STORAGE_ENABLE_FAT32_WRITE_VALUE}
    BH_STORAGE_ENABLE_FAT32_CHECK=${BH_STORAGE_ENABLE_FAT32_CHECK_VALUE}
    BH_STORAGE_ENABLE_SD=${BH_STORAGE_ENABLE_SD_VALUE}
    BH_STORAGE_ENABLE_FLASH=${BH_STORAGE_ENABLE_FLASH_VALUE})
target_include_directories(bharat_stacks_storage PUBLIC ../include)
target_include_directories(bharat_stacks_storage PRIVATE ../../kernel/include)
target_include_directories(bharat_stacks_storage PRIVATE ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_stacks_storage PRIVATE bharat_user_buildopts bharat_freestanding bharat_generated_includes)
