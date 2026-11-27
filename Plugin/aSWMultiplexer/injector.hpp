#pragma once

#include <vector>
#include <cstdint>
#include <string>

#include "mapping.hpp"      // SlotDescriptor, ModuleDescriptor
#include "csv_loader.hpp"   // CSVSlot

// Resolve everything a module needs before mapping: plugin header, runtime
// load-order index / FE slot, CSV routing (target dummy plugin + its runtime
// index) and exclusions (protected / system-dependent / inactive).
void prepare_modules(SlotDescriptor& slot, const std::vector<CSVSlot>& csvSlots);

// Mount BA2 archives for the mods in this slot (discovery only, no mount yet).
bool mount_archives(SlotDescriptor& slot);

// Build form ID maps for this slot. Each owned record of a multiplexable
// module gets a unique FormID inside its CSV dummy plugin.
bool build_form_maps(SlotDescriptor& slot);

// Inject records for this slot using CSV mapping (currently a logging stub:
// no forms are created in the dummy plugins yet).
bool inject_records(
    const SlotDescriptor& slot,
    const std::vector<CSVSlot>& csvSlots
);

// Injection subsystem context
struct InjectionContext
{
    const SlotDescriptor* slot = nullptr;
    const std::vector<ModuleDescriptor>* modules = nullptr;
};

// Initialize injection context and publish the runtime rewrite table.
// 'slot' must outlive the plugin (keep it in a global).
void InitInjectionContext(
    const SlotDescriptor& slot,
    const std::vector<ModuleDescriptor>& modules
);

// Number of FormIDs in the published rewrite table.
std::size_t GetRewriteTableSize();

// Resolve and possibly rewrite a FormID. Lock-free and safe to call from any
// thread (the game calls LookupFormByID from worker threads).
uint32_t ResolveAndRewriteFormID(uint32_t formID);

// Explain why a FormID was rewritten (or not).
std::string ExplainFormIDRewrite(uint32_t originalFormID, uint32_t rewrittenFormID);
