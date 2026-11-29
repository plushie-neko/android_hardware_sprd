/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <hardware/hardware.h>
#include <hardware/memtrack.h>
#include <stddef.h>
#include <sys/types.h>

static int sprd_memtrack_init(const struct memtrack_module* module) {
    (void)module;
    return 0;
}

static int sprd_memtrack_get_memory(const struct memtrack_module* module, pid_t pid, int type,
                                    struct memtrack_record* records, size_t* num_records) {
    (void)module;
    (void)pid;

    if (num_records == NULL) {
        return -EINVAL;
    }

    if (type != MEMTRACK_TYPE_GL && type != MEMTRACK_TYPE_GRAPHICS) {
        return -ENODEV;
    }

    const size_t capacity = *num_records;
    *num_records = 1;

    if (capacity == 0) {
        return 0;
    }
    if (records == NULL) {
        return -EINVAL;
    }

    records[0].size_in_bytes = 0;
    records[0].flags = MEMTRACK_FLAG_SMAPS_UNACCOUNTED | MEMTRACK_FLAG_PRIVATE |
                       MEMTRACK_FLAG_NONSECURE;
    return 0;
}

static struct hw_module_methods_t memtrack_module_methods = {
    .open = NULL,
};

struct memtrack_module HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = MEMTRACK_MODULE_API_VERSION_0_1,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = MEMTRACK_HARDWARE_MODULE_ID,
        .name = "Unisoc SC7731E Memtrack HAL",
        .author = "The LineageOS Project",
        .methods = &memtrack_module_methods,
    },
    .init = sprd_memtrack_init,
    .getMemory = sprd_memtrack_get_memory,
};
