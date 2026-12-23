/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>

// SurfaceFlinger sends a frame, and the next one follows after this time.
void onFrame(int32_t intervalNs);
