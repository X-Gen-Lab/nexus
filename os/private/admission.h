/**
 * \file            admission.h
 * \brief           Disjoint byte storage shared by the static OS backends
 * \author          Nexus Team
 */
#ifndef NEXUS_OS_PRIVATE_ADMISSION_H
#define NEXUS_OS_PRIVATE_ADMISSION_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** \brief Reject wrapping or overlapping known caller storage intervals. */
static bool storage_disjoint(const void* control, size_t control_bytes,
                             const void* storage, size_t storage_bytes) {
    uintptr_t control_begin = (uintptr_t)control;
    uintptr_t storage_begin = (uintptr_t)storage;
    if (control_bytes > UINTPTR_MAX - control_begin ||
        storage_bytes > UINTPTR_MAX - storage_begin) {
        return false;
    }
    return control_begin + control_bytes <= storage_begin ||
           storage_begin + storage_bytes <= control_begin;
}

/** \brief Check known spans before reading the first byte of the name. */
static bool task_inputs_valid(const void* control, size_t control_bytes,
                              const char* name, const void* stack,
                              size_t stack_bytes, const void* context) {
    return name != NULL &&
           storage_disjoint(control, control_bytes, stack, stack_bytes) &&
           storage_disjoint(name, 1, control, control_bytes) &&
           storage_disjoint(name, 1, stack, stack_bytes) &&
           (context == NULL ||
            (storage_disjoint(context, 1, control, control_bytes) &&
             storage_disjoint(context, 1, stack, stack_bytes))) &&
           name[0] != '\0';
}

#endif /* NEXUS_OS_PRIVATE_ADMISSION_H */
