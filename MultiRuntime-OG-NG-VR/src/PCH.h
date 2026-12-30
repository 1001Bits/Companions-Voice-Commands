#pragma once

#include "F4SE/F4SE.h"

#include "RE/Bethesda/Actor.h"
#include "RE/Bethesda/BGSInventoryItem.h"
#include "RE/Bethesda/BGSPrimitive.h"
#include "RE/Bethesda/BSFixedString.h"
#include "RE/Bethesda/BSScript/IObjectHandlePolicy.h"
#include "RE/Bethesda/BSScript/IStackCallbackFunctor.h"
#include "RE/Bethesda/BSScript/IVirtualMachine.h"
#include "RE/Bethesda/BSScript/Object.h"
#include "RE/Bethesda/BSScript/ObjectTypeInfo.h"
#include "RE/Bethesda/BSScript/Variable.h"
#include "RE/Bethesda/BSScriptUtil.h"
#include "RE/Bethesda/BSTSmartPointer.h"
#include "RE/Bethesda/FormUtil.h"
#include "RE/Bethesda/GameScript.h"
#include "RE/Bethesda/PlayerCharacter.h"
#include "RE/Bethesda/TESBoundObjects.h"
#include "RE/Bethesda/TESDataHandler.h"
#include "RE/Bethesda/TESFaction.h"
#include "RE/Bethesda/TESForms.h"
#include "RE/Bethesda/TESObjectREFRs.h"
#include "RE/Bethesda/TESPackages.h"
#include "RE/Bethesda/TESWorldSpace.h"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/msvc_sink.h>

namespace logger = F4SE::log;

using namespace std::literals;

#define DLLEXPORT __declspec(dllexport)
