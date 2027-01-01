option(BH_STORAGE_ENABLE_FAT32 "Build the read-only FAT32 filesystem engine" ON)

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
if(BH_STORAGE_ENABLE_FAT32)
    list(APPEND BHARAT_STORAGE_SOURCES fs/fat32/fat32.c)
    set(BH_STORAGE_ENABLE_FAT32_VALUE 1)
else()
    set(BH_STORAGE_ENABLE_FAT32_VALUE 0)
endif()

add_library(bharat_stacks_storage STATIC ${BHARAT_STORAGE_SOURCES})
target_compile_definitions(bharat_stacks_storage PUBLIC
    BH_STORAGE_ENABLE_FAT32=${BH_STORAGE_ENABLE_FAT32_VALUE})
target_include_directories(bharat_stacks_storage PUBLIC ../include)
target_include_directories(bharat_stacks_storage PRIVATE ../../kernel/include)
target_include_directories(bharat_stacks_storage PRIVATE ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_stacks_storage PRIVATE bharat_user_buildopts bharat_freestanding bharat_generated_includes)
