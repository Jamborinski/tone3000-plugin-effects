// Core-owned hardware stage boundary. The emulation headers are framework-free
// and are reused unchanged because these are the exact stages called by the
// JUCE Opto, FET, Bus, Studio FET, and Studio VCA paths.
#pragma once

#include "hardware/ConvolutionEngine.h"
#include "hardware/HardwareMeasurements.h"
#include "hardware/TransformerEmulation.h"
#include "hardware/TubeEmulation.h"
