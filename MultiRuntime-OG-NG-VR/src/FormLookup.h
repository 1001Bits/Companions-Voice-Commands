#pragma once

// Safe replacement for RE::TESForm::GetFormByID on AE-class runtimes.
//
// CommonLib's GetFormByID reads the engine's all-forms hash map through
// REL::RelocationID(422985, 2689178) and its lock through (691815, 2689189).
// Both NG ids exist only in the 1.10.984 address library — they are ABSENT from
// 1.11.191, 1.11.221 and 1.11.240, so on those builds the lookup dereferences a
// wild pointer (observed: 0x700000008) and access-violates on the first call.
// That is what crashed the game on "call Codsworth".
//
// Include AFTER PCH.h — this header names RE types without pulling them in,
// deliberately, so CompanionCall.h can stay free of CommonLibF4 includes.
namespace CompanionCall
{
    // The all-forms lookup, resolved correctly on every supported runtime.
    // Returns nullptr rather than faulting if the map cannot be trusted.
    RE::TESForm* SafeFormByID(std::uint32_t a_formID);

    // Seeds a BSScrapArray's allocator with this thread's scrap heap.
    //
    // BSScrapArrayAllocator::allocate() lazily fetches the heap via
    // MemoryManager::GetSingleton(), bound to RelocationID(343176, 2193197) - and that
    // NG id is absent on AE-class builds, so the call jumps into hyperspace and the
    // game dies the moment anything resizes a scrap array. (Crashed on "call Dogmeat":
    // the Papyrus bridge functor does args->resize(1).) GetThreadScrapHeap's own
    // relocation IS alive on 240, so we resolve the manager from the AE id, fetch the
    // heap, and write it into the array's allocator slot - which is member 0 of the
    // allocator, which is member 0 of BSTArray - before any resize happens.
    // Returns false if the heap could not be obtained; the caller must then not resize.
    bool SeedScrapAllocator(void* a_scrapArray);

    // Safe replacement for RE::PlayerCharacter::GetSingleton(). CommonLib binds it
    // to RelocationID(303410, 2690919), and that NG id is absent on AE-class builds
    // too, so the stock getter hands back a garbage player pointer that every
    // caller then dereferences.
    RE::PlayerCharacter* SafePlayer();

    // Safe replacement for TESDataHandler::LookupForm. CommonLib's version is a
    // header inline whose last line is `return TESForm::GetFormByID(formID);` —
    // i.e. it funnels into the same dead all-forms map, so fixing the data-handler
    // pointer alone was not enough. This repeats its load-order math and then goes
    // through SafeFormByID.
    RE::TESForm* SafeLookupForm(RE::TESDataHandler* a_dh, std::uint32_t a_rawFormID,
                                std::string_view a_modName);

    template <class T>
    T* SafeLookupFormAs(RE::TESDataHandler* a_dh, std::uint32_t a_rawFormID,
                        std::string_view a_modName)
    {
        auto* form = SafeLookupForm(a_dh, a_rawFormID, a_modName);
        return (form && form->Is(T::FORM_ID)) ? form->As<T>() : nullptr;
    }

    // Typed form, mirroring RE::TESForm::GetFormByID<T>.
    template <class T>
    T* SafeFormByIDAs(std::uint32_t a_formID)
    {
        auto* form = SafeFormByID(a_formID);
        return form ? form->As<T>() : nullptr;
    }
}
