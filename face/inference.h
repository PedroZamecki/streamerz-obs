// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tracking.h"
namespace face {
std::unique_ptr<Tracker> cpu_tracker();
std::unique_ptr<Tracker> vulkan_tracker();
}
