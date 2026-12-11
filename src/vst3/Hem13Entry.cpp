// =============================================================================
//  HEM-13-CLEANER — VST3 factory (compile-time class factory)
// =============================================================================
#include "Hem13Vst3.hpp"
#include "public.sdk/source/main/pluginfactory_constexpr.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"

BEGIN_FACTORY_DEF("The Hybrid Elite Mafia", "", "", 1)
    DEF_CLASS(hem13::vst::kHem13ProcessorUID,
              Steinberg::PClassInfo::kManyInstances,
              kVstAudioEffectClass,
              "HEM-13-CLEANER",
              0,                                   // single component: not distributable
              "Fx|Restoration",
              "0.2.0",
              kVstVersionString,
              hem13::vst::Hem13Effect::createInstance,
              nullptr)
END_FACTORY
