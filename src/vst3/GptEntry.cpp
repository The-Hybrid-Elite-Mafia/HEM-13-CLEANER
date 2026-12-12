// =============================================================================
//  HEM-13-CLEANER (GPT version) - VST3 factory
// =============================================================================
#include "GptVst3.hpp"
#include "public.sdk/source/main/pluginfactory_constexpr.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"

BEGIN_FACTORY_DEF("The Hybrid Elite Mafia", "", "", 1)
    DEF_CLASS(hemgpt::kGptProcessorUID,
              Steinberg::PClassInfo::kManyInstances,
              kVstAudioEffectClass,
              "HEM-13-CLEANER GPT",
              0,                                   // single component: not distributable
              "Fx|Restoration",
              "0.1.4",
              kVstVersionString,
              hemgpt::GptEffect::createInstance,
              nullptr)
END_FACTORY
