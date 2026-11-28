// HardwareMeasurements_Compat.h — Redirects to shared AnalogEmulation library

#pragma once

#include "HardwareProfiles.h"

namespace HardwareEmulation {
    using namespace AnalogEmulation;
    using HardwareProfiles = AnalogEmulation::HardwareProfileLibrary;
}
