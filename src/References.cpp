#include "Manager.h"
#include "RefreshEvents.h"
#include "Utils.h"
#include <chrono>

namespace
{
	Refresh::Events events;
	Refresh::ConditionalIndex tracked;
	std::atomic_bool reset{ true };

	struct LoadedSink final : RE::BSTEventSink<RE::TESObjectLoadedEvent>, RE::BSTEventSink<RE::TESCellAttachDetachEvent>
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* event,
			RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
		{
			if (event)
				events.notify(event->formID, event->loaded);
			return RE::BSEventNotifyControl::kContinue;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::TESCellAttachDetachEvent* event,
			RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override
		{
			if (event && event->reference)
				events.notify(event->reference->formID, event->attached);
			return RE::BSEventNotifyControl::kContinue;
		}
	};

}

void Manager::installReferenceEvents()
{
	if (m_updateInterval <= 0.0f || !hasConditionalTranslations())
		return;

	static LoadedSink sink;
	auto holder = RE::ScriptEventSourceHolder::GetSingleton();
	holder->AddEventSink<RE::TESObjectLoadedEvent>(&sink);
	holder->AddEventSink<RE::TESCellAttachDetachEvent>(&sink);
}

void Manager::resetReferences()
{
	events.clear();
	reset = true;
}

void Manager::refreshReferences(bool due)
{
	static std::vector<RE::FormID> seed;
	static std::size_t offset{};
	static bool polling{};
	static RE::FormID cursor{};
	static RE::FormID lastCell{};
	static bool wasInterior{};
	auto player = RE::PlayerCharacter::GetSingleton();
	auto cell = player ? player->GetParentCell() : nullptr;
	auto tes = RE::TES::GetSingleton();
	if (!tes || !cell || !cell->IsAttached())
		return;

	const bool entered = lastCell != cell->formID;
	if (!due && !entered && !polling && offset == seed.size() && !events.waiting() && !reset)
		return;

	using Clock = std::chrono::steady_clock;
	const auto deadline = Clock::now() + std::chrono::microseconds{ 750 };

	// Keep only IDs between updates. Resolve references on the game thread.
	const auto resolve = [cell](RE::FormID id) {
		auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
		if (!supportsConditions(ref))
			return static_cast<RE::TESObjectREFR*>(nullptr);
		auto parent = ref->GetParentCell();
		if (parent && (!parent->IsAttached() ||
			(parent != cell && (parent->IsInteriorCell() || cell->IsInteriorCell()))))
			return static_cast<RE::TESObjectREFR*>(nullptr);
		return ref;
	};

	const auto collect = [&](RE::TESObjectREFR* ref) {
		if (supportsConditions(ref))
			seed.push_back(ref->formID);
		return RE::BSContainer::ForEachResult::kContinue;
	};

	const bool recover = events.needsRecovery();
	if (reset.exchange(false) || recover || (wasInterior && !cell->IsInteriorCell()))
	{
		tracked.clear();
		seed.clear();
		offset = 0;
		polling = false;
		tes->ForEachReference(collect);
	}
	else if (cell->formID != lastCell)
	{
		// Teleports can reuse references without object-load events.
		if (cell->IsInteriorCell())
		{
			tracked.clear();
			seed.clear();
			offset = 0;
			polling = false;
		}
		cell->ForEachReference(collect);
	}
	lastCell = cell->formID;
	wasInterior = cell->IsInteriorCell();

	const auto index = [&](RE::FormID id) {
		const auto ref = resolve(id);
		if (!ref)
			return;
		const auto source = Utils::getSourceFormID(ref);
		if (!source || isPlayer(source))
			return;

		const auto [begin, end] = m_constTranslation.equal_range(source);
		for (auto it = begin; it != end; ++it)
		{
			if (it->second.conditions)
			{
				tracked.track(id, ref->GetBaseObject()->formID);
				break;
			}
		}
	};
	// Resume by ID. Never retain a game pointer or an iterator across frames.
	if (due && !polling)
	{
		cursor = 0;
		polling = true;
	}

	unsigned remaining = 128;
	while (remaining && offset < seed.size() && Clock::now() < deadline)
	{
		const auto id = seed[offset++];
		--remaining;
		if (!events.changed(id))
			index(id);
	}
	if (offset != seed.size())
		return;
	seed.clear();
	offset = 0;

	bool pendingCrosshair = false;
	unsigned updates = 0;
	static bool preferEvent = true;
	while (remaining && updates < 32 && Clock::now() < deadline)
	{
		Refresh::Change change{};
		RE::FormID id{};
		if ((preferEvent || !polling) && events.pop(change))
		{
			preferEvent = false;
			tracked.erase(change.id);
			if (change.loaded)
				index(change.id);
		}
		else if (polling)
		{
			preferEvent = true;
			if (!tracked.next(cursor, id))
			{
				polling = false;
				continue;
			}
			auto ref = resolve(id);
			if (!events.changed(id) && ref && ref->GetBaseObject()->formID == cursor)
			{
				updateConditions(ref, &pendingCrosshair);
				++updates;
			}
			else
				tracked.erase(id);
		}
		else
			break;
		--remaining;
	}

	if (pendingCrosshair)
		player->GetPlayerFlags().shouldUpdateCrosshair = true;
}
