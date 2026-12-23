/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <dlfcn.h>
#include <log/log.h>

#define EXPORT __attribute__((visibility("default")))

// Finds the function of the interface library that one of ours takes the place of
template <typename Function>
Function* getOriginal(const char* symbol) {
    void* function = dlsym(RTLD_NEXT, symbol);
    LOG_ALWAYS_FATAL_IF(function == nullptr, "%s not found: %s", symbol, dlerror());
    return reinterpret_cast<Function*>(function);
}
