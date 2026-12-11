#pragma once

// RiffForge Studio's VST3 host -- include this one header to get all of it.
//
//   Vst3Scanner.hpp  find the plugins installed on the computer (with a
//                    cache file and crash protection)
//   Vst3Plugin.hpp   one loaded effect or instrument: audio, parameters,
//                    MIDI, bypass, wet/dry, saved state, editor window
//   InsertChain.hpp  the 6 insert slots of a mixer channel / master / bus
//
// Built on the official Steinberg VST3 SDK (MIT licensed since 3.8.0). The
// SDK's own headers are used only inside src/vst and never appear here.

#include "vst/InsertChain.hpp"
#include "vst/Vst3Plugin.hpp"
#include "vst/Vst3Scanner.hpp"
