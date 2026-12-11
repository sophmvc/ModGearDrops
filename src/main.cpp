// Mod Gear Drops - Copyright (C) 2026 stonicat
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
// option) any later version. It is distributed WITHOUT ANY WARRANTY; see LICENSE for details.
// Mod Gear Drops
// Enemies sometimes drop an armor piece, piece of clothing or weapon from the mods in the load order. The pool is built
// when the game loads: every playable, named armor / weapon of every non-official plugin, minus items that carry
// scripts (framework devices, quest items) and plugins / keywords on the exclude lists. A page in SKSE Menu Framework
// sets the chance and who drops, and turns each mod's items on or off, at once. Nothing is added to leveled lists and
// nothing goes into the save except the dropped items themselves.
//
//   Data/SKSE/Plugins/ModGearDrops.json        shipped defaults
//   Data/SKSE/Plugins/ModGearDrops_User.json   the player's choices from the page
#include "Util.h"
#include "Menu.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <unordered_set>

namespace
{
	using json = nlohmann::json;
	constexpr const char* kDefaults = "Data/SKSE/Plugins/ModGearDrops.json";
	constexpr const char* kUser = "Data/SKSE/Plugins/ModGearDrops_User.json";

	enum Who { kAll, kWomen, kMen };
	enum Fit { kFitPlayer, kFitVictim, kFitAny };

	struct Settings
	{
		int chance = 10;     // % per death
		int who = kAll;      // which deaths roll
		int fit = kFitPlayer;  // whose body the armor must have a model for
		bool hostileOnly = true;
		bool armor = true;
		bool weapons = true;
		bool evenPerMod = true;  // pick a mod first, then an item: big packs do not drown the small ones
	} S, SDef;

	struct Mod
	{
		std::string name, key;
		std::vector<RE::TESBoundObject*> female, male, any, weapons;  // armor with a woman's / a man's / either model
		bool defOn = true;
		bool on = true;
	};

	struct Lists
	{
		std::vector<std::string> official{ "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm", "cc*sse0*", "_resourcepack.esl" };
		std::vector<std::string> offPlugins, offKeywords;
	} L;

	std::mutex g_lock;
	std::vector<Mod> g_mods;
	std::set<std::string> g_userOn, g_userOff;
	bool g_ready = false;
	int g_skippedScripted = 0, g_skippedKeyword = 0, g_drops = 0;
	std::mt19937 g_rng{ std::random_device{}() };

	// ---------------------------------------------------------------- settings
	void ReadSettings(const json& j, Settings& s)
	{
		if (!j.is_object()) return;
		// a hand-edited file with a wrong type must not throw (that would end the game at the main menu)
		auto num = [&](const char* k, int& v, int lo, int hi) {
			if (j.contains(k) && j[k].is_number()) v = std::clamp(static_cast<int>(j[k].get<double>()), lo, hi);
		};
		auto flag = [&](const char* k, bool& v) {
			if (j.contains(k) && (j[k].is_boolean() || j[k].is_number())) v = j[k].is_boolean() ? j[k].get<bool>() : j[k].get<double>() != 0.0;
		};
		num("chance", s.chance, 0, 100);
		num("who", s.who, 0, 2);
		num("fit", s.fit, 0, 2);
		flag("hostileOnly", s.hostileOnly);
		flag("armor", s.armor);
		flag("weapons", s.weapons);
		flag("evenPerMod", s.evenPerMod);
	}

	void LoadConfig()
	{
		auto j = util::ReadJson(kDefaults);
		if (j.is_object()) {
			if (auto v = util::LowerList(j, "officialPlugins"); !v.empty())
				L.official = std::move(v);
			L.offPlugins = util::LowerList(j, "offByDefault");
			L.offKeywords = util::LowerList(j, "excludeKeywords");
			ReadSettings(j, SDef);
		} else
			SKSE::log::warn("{} missing: built-in defaults", kDefaults);
		S = SDef;
		auto u = util::ReadUserJson(kUser);
		ReadSettings(u, S);
		for (auto& s : util::LowerList(u, "on")) g_userOn.insert(s);
		for (auto& s : util::LowerList(u, "off")) g_userOff.insert(s);
	}

	void SaveUser()
	{
		// only what differs from the shipped defaults, so a later change of a default still reaches this player
		json j = json::object();
		if (S.chance != SDef.chance) j["chance"] = S.chance;
		if (S.who != SDef.who) j["who"] = S.who;
		if (S.fit != SDef.fit) j["fit"] = S.fit;
		if (S.hostileOnly != SDef.hostileOnly) j["hostileOnly"] = S.hostileOnly;
		if (S.armor != SDef.armor) j["armor"] = S.armor;
		if (S.weapons != SDef.weapons) j["weapons"] = S.weapons;
		if (S.evenPerMod != SDef.evenPerMod) j["evenPerMod"] = S.evenPerMod;
		j["on"] = std::vector<std::string>(g_userOn.begin(), g_userOn.end());
		j["off"] = std::vector<std::string>(g_userOff.begin(), g_userOff.end());
		util::WriteJson(kUser, j);
	}

	// ---------------------------------------------------------------- items that carry scripts
	// The game keeps no flag for that at run time, so each active plugin's WEAP / ARMO groups are read once from disk:
	// any record (original or override) with a VMAD marks the item. Compressed records are skipped (official masters
	// only, in practice, and their items are not in the pool anyway).
	std::unordered_set<RE::FormID> ScanScripted()
	{
		std::unordered_set<RE::FormID> out;
		std::map<std::string, int> compressed;
		auto* dh = RE::TESDataHandler::GetSingleton();
		std::vector<RE::TESFile*> files;
		for (std::uint32_t i = 0; i < dh->GetLoadedModCount(); ++i) files.push_back(dh->GetLoadedMods()[i]);
		for (std::uint32_t i = 0; i < dh->GetLoadedLightModCount(); ++i) files.push_back(dh->GetLoadedLightMods()[i]);
		std::vector<char> buf;
		for (auto* f : files) {
			if (!f) continue;
			std::ifstream in(std::filesystem::path("Data") / std::string(f->GetFilename()), std::ios::binary);
			char hdr[24];
			if (!in || !in.read(hdr, 24) || std::memcmp(hdr, "TES4", 4) != 0) continue;
			std::uint32_t sz;
			std::memcpy(&sz, hdr + 4, 4);
			in.seekg(sz, std::ios::cur);
			while (in.read(hdr, 24)) {
				if (std::memcmp(hdr, "GRUP", 4) != 0) break;
				std::uint32_t gsize;
				std::int32_t gtype;
				std::memcpy(&gsize, hdr + 4, 4);
				std::memcpy(&gtype, hdr + 12, 4);
				if (gsize < 24) break;
				std::streamoff end = static_cast<std::streamoff>(in.tellg()) + (gsize - 24);
				if (gtype != 0 || (std::memcmp(hdr + 8, "ARMO", 4) != 0 && std::memcmp(hdr + 8, "WEAP", 4) != 0)) {
					in.seekg(end);
					continue;
				}
				while (static_cast<std::streamoff>(in.tellg()) < end && in.read(hdr, 24)) {
					std::uint32_t rsize, flags, raw;
					std::memcpy(&rsize, hdr + 4, 4);
					std::memcpy(&flags, hdr + 8, 4);
					std::memcpy(&raw, hdr + 12, 4);
					if (std::memcmp(hdr, "GRUP", 4) == 0) {
						in.seekg(rsize >= 24 ? rsize - 24 : 0, std::ios::cur);
						continue;
					}
					if (flags & 0x40000) {  // not inflated (no zlib here): such an item is not checked for scripts
						++compressed[std::string(f->GetFilename())];
						in.seekg(rsize, std::ios::cur);
						continue;
					}
					if (rsize > (16u << 20) || static_cast<std::streamoff>(rsize) > end - static_cast<std::streamoff>(in.tellg()))
						break;  // a damaged record: leave the rest of this group
					buf.resize(rsize);
					if (!in.read(buf.data(), rsize)) break;
					std::size_t o = 0;
					std::uint32_t big = 0;
					while (o + 6 <= rsize) {
						std::uint16_t n;
						std::memcpy(&n, &buf[o + 4], 2);
						std::uint32_t len = big ? big : n;
						big = 0;
						if (std::memcmp(&buf[o], "XXXX", 4) == 0 && o + 10 <= rsize) {
							std::memcpy(&big, &buf[o + 6], 4);
							o += 6 + n;
							continue;
						}
						if (std::memcmp(&buf[o], "VMAD", 4) == 0) {
							out.insert(f->GetRuntimeFormID(raw));
							break;
						}
						o += 6 + len;
					}
				}
				in.clear();
				in.seekg(end);
			}
		}
		for (auto& [file, n] : compressed)
			if (!util::AnyGlob(L.official, util::Lower(file)))
				SKSE::log::warn("{}: {} compressed armor / weapon records not checked for scripts", file, n);
		return out;
	}

	// ---------------------------------------------------------------- the pool
	constexpr std::uint32_t kNonPlayableRecord = 1 << 2;

	bool KeywordOff(const RE::BGSKeywordForm* kwf)
	{
		if (!kwf || L.offKeywords.empty()) return false;
		for (auto* kw : kwf->GetKeywords()) {
			const char* e = kw ? kw->GetFormEditorID() : nullptr;
			if (e && *e && util::AnyGlob(L.offKeywords, util::Lower(e)))
				return true;
		}
		return false;
	}

	bool HasModelFor(RE::TESObjectARMO* a, int sex)
	{
		for (auto* aa : a->armorAddons) {
			if (!aa) continue;
			const char* m = aa->bipedModels[sex].GetModel();
			if (m && *m) return true;
		}
		return false;
	}

	Mod& ModFor(std::map<std::string, Mod>& by, const std::string& file)
	{
		auto key = util::Lower(file);
		auto& m = by[key];
		if (m.key.empty()) {
			m.key = key;
			m.name = file;
			m.defOn = !util::AnyGlob(L.offPlugins, key);
		}
		return m;
	}

	void BuildPool()
	{
		auto t0 = std::chrono::steady_clock::now();
		std::unordered_set<RE::FormID> scripted;
		try {
			scripted = ScanScripted();
		} catch (const std::exception& e) {
			SKSE::log::error("reading the plugins for scripts failed ({}): no item is left out for scripts", e.what());
		}
		auto* dh = RE::TESDataHandler::GetSingleton();
		std::map<std::string, Mod> by;
		auto modItem = [&](RE::TESBoundObject* o, std::string& file) {
			const char* name = o->GetName();
			if (!name || !*name) return false;
			file = util::FileOf(o);
			if (file.empty() || util::AnyGlob(L.official, util::Lower(file))) return false;
			if (scripted.contains(o->GetFormID())) {
				++g_skippedScripted;
				return false;
			}
			if (KeywordOff(o->As<RE::BGSKeywordForm>())) {
				++g_skippedKeyword;
				return false;
			}
			return true;
		};
		std::string file;
		for (auto* a : dh->GetFormArray<RE::TESObjectARMO>()) {
			if (!a || (a->formFlags & kNonPlayableRecord) || a->armorAddons.empty() || a->GetSlotMask() == RE::BGSBipedObjectForm::BipedObjectSlot::kNone)
				continue;
			if (a->templateArmor || !modItem(a, file)) continue;
			bool f = HasModelFor(a, RE::SEXES::kFemale), m = HasModelFor(a, RE::SEXES::kMale);
			if (!f && !m) continue;
			auto& mod = ModFor(by, file);
			if (f) mod.female.push_back(a);
			if (m) mod.male.push_back(a);
			mod.any.push_back(a);
		}
		for (auto* w : dh->GetFormArray<RE::TESObjectWEAP>()) {
			if (!w || (w->formFlags & kNonPlayableRecord) || w->weaponData.flags.any(RE::TESObjectWEAP::Data::Flag::kNonPlayable) || w->IsBound())
				continue;
			const char* model = w->GetModel();
			if (!model || !*model || w->templateWeapon || !modItem(w, file)) continue;
			ModFor(by, file).weapons.push_back(w);
		}
		std::size_t items = 0;
		for (auto& [k, m] : by) {
			items += m.any.size() + m.weapons.size();
			g_mods.push_back(std::move(m));
		}
		for (auto& m : g_mods)
			m.on = g_userOn.contains(m.key) ? true : g_userOff.contains(m.key) ? false : m.defOn;
		auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
		SKSE::log::info("pool: about {} items from {} mods ({} ms); left out: {} with scripts, {} by keyword", items, g_mods.size(), ms,
			g_skippedScripted, g_skippedKeyword);
		for (auto& m : g_mods)
			SKSE::log::info("  {:<44} women {:>4}  men {:>4}  weapons {:>4}  {}", m.name, m.female.size(), m.male.size(), m.weapons.size(), m.on ? "on" : "off");
	}

	// sex: which armor list (0 man, 1 woman, -1 either)
	RE::TESBoundObject* Pick(int sex)
	{
		auto lists = [&](const Mod& m, std::vector<const std::vector<RE::TESBoundObject*>*>& out) {
			out.clear();
			if (S.armor) {
				auto& l = sex == 1 ? m.female : sex == 0 ? m.male : m.any;
				if (!l.empty()) out.push_back(&l);
			}
			if (S.weapons && !m.weapons.empty()) out.push_back(&m.weapons);
		};
		std::vector<const std::vector<RE::TESBoundObject*>*> ls;
		std::vector<const Mod*> mods;
		std::vector<double> weights;
		for (auto& m : g_mods) {
			if (!m.on) continue;
			lists(m, ls);
			std::size_t n = 0;
			for (auto* l : ls) n += l->size();
			if (!n) continue;
			mods.push_back(&m);
			weights.push_back(S.evenPerMod ? 1.0 : static_cast<double>(n));
		}
		if (mods.empty()) return nullptr;
		std::discrete_distribution<std::size_t> dm(weights.begin(), weights.end());
		lists(*mods[dm(g_rng)], ls);
		std::size_t n = 0;
		for (auto* l : ls) n += l->size();
		auto k = std::uniform_int_distribution<std::size_t>(0, n - 1)(g_rng);
		for (auto* l : ls) {
			if (k < l->size()) return (*l)[k];
			k -= l->size();
		}
		return nullptr;
	}

	int FitSex(RE::Actor* victim)
	{
		RE::Actor* who = S.fit == kFitPlayer ? RE::PlayerCharacter::GetSingleton() : S.fit == kFitVictim ? victim : nullptr;
		auto* base = who ? who->GetActorBase() : nullptr;
		return base ? (base->IsFemale() ? 1 : 0) : -1;
	}

	// ---------------------------------------------------------------- deaths
	struct DeathSink : RE::BSTEventSink<RE::TESDeathEvent>
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* e, RE::BSTEventSource<RE::TESDeathEvent>*) override
		{
			if (!e || !e->dead || !e->actorDying) return RE::BSEventNotifyControl::kContinue;
			auto* victim = e->actorDying->As<RE::Actor>();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!victim || victim == player || victim->IsPlayerTeammate() || victim->IsCommandedActor() || victim->IsSummoned())
				return RE::BSEventNotifyControl::kContinue;
			auto* base = victim->GetActorBase();
			auto* npcKw = RE::TESForm::LookupByID<RE::BGSKeyword>(0x13794);  // ActorTypeNPC
			if (!base || !npcKw || !victim->HasKeyword(npcKw))
				return RE::BSEventNotifyControl::kContinue;

			std::lock_guard l(g_lock);
			if (!g_ready || S.chance <= 0) return RE::BSEventNotifyControl::kContinue;
			bool female = base->IsFemale();
			if ((S.who == kWomen && !female) || (S.who == kMen && female))
				return RE::BSEventNotifyControl::kContinue;
			if (S.hostileOnly) {
				auto* killer = e->actorKiller ? e->actorKiller->As<RE::Actor>() : nullptr;
				bool byUs = killer && (killer == player || killer->IsPlayerTeammate());
				if (!byUs && !victim->IsHostileToActor(player))
					return RE::BSEventNotifyControl::kContinue;
			}
			if (std::uniform_int_distribution<int>(1, 100)(g_rng) > S.chance)
				return RE::BSEventNotifyControl::kContinue;
			auto* item = Pick(FitSex(victim));
			if (!item) return RE::BSEventNotifyControl::kContinue;
			++g_drops;
			SKSE::log::info("drop: {} [{} {:08X}] on {}", item->GetName(), util::FileOf(item), item->GetFormID(), [&] { const char* n = victim->GetDisplayFullName(); return n ? n : ""; }());
			auto h = victim->CreateRefHandle();
			SKSE::GetTaskInterface()->AddTask([h, item]() {
				if (auto ref = h.get())
					ref->AddObjectToContainer(item, nullptr, 1, nullptr);
			});
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_sink;

	// ---------------------------------------------------------------- the page
	char g_filter[128] = "";
	std::string g_lastTest;

	void SetMods(const std::vector<std::pair<std::size_t, bool>>& changes)
	{
		for (auto& [i, on] : changes) {
			auto& m = g_mods[i];
			m.on = on;
			g_userOn.erase(m.key);
			g_userOff.erase(m.key);
			if (on != m.defOn)
				(on ? g_userOn : g_userOff).insert(m.key);
		}
	}

	void __stdcall Render()
	{
		std::lock_guard l(g_lock);
		if (!g_ready) {
			ig::igTextWrapped("The item pool is built once the game has loaded its data.");
			return;
		}
		bool dirty = false;
		ig::igTextWrapped("Enemies sometimes drop a piece of armor, clothing or a weapon from your mods. Changes apply at once and are kept for every save.");

		ig::igSeparatorText("Drops");
		ig::igSetNextItemWidth(300.0f);
		ig::igSliderInt("Chance per death", &S.chance, 0, 100, "%d%%", ig::kSliderAlwaysClamp);
		if (ig::igIsItemDeactivatedAfterEdit()) dirty = true;
		ig::igSetNextItemWidth(300.0f);
		dirty |= ig::igCombo_Str("Who drops", &S.who, "Everyone\0Women only\0Men only\0", -1);
		ig::igSetNextItemWidth(300.0f);
		dirty |= ig::igCombo_Str("Armor fits", &S.fit, "Your body (the player's sex)\0The body of the one who drops it\0Anyone\0", -1);
		dirty |= ig::igCheckbox("Only enemies (hostile to you, or killed by you or your followers)", &S.hostileOnly);
		dirty |= ig::igCheckbox("Armor and clothing", &S.armor);
		ig::igSameLine(0.0f, -1.0f);
		dirty |= ig::igCheckbox("Weapons", &S.weapons);
		dirty |= ig::igCheckbox("Every mod equally likely (else every item equally likely)", &S.evenPerMod);
		ig::igTextDisabled("%d drops this session. Only people drop gear; creatures, summons and followers do not.", g_drops);
		if (ig::igButton("Give me one drop now (test)", ig::ImVec2{ 0, 0 })) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (auto* item = Pick(FitSex(player))) {
				g_lastTest = std::string(item->GetName()) + "  (" + util::FileOf(item) + ")";
				SKSE::GetTaskInterface()->AddTask([item]() { RE::PlayerCharacter::GetSingleton()->AddObjectToContainer(item, nullptr, 1, nullptr); });
			} else
				g_lastTest = "nothing to drop: no mod is on";
		}
		if (!g_lastTest.empty()) {
			ig::igSameLine(0.0f, -1.0f);
			ig::igTextUnformatted(g_lastTest.c_str(), nullptr);
		}

		ig::igSeparatorText("Mods");
		int off = 0;
		for (auto& m : g_mods) off += m.on ? 0 : 1;
		ig::igText("%d of %d mods drop their items. Untick a mod to keep its items out.", static_cast<int>(g_mods.size()) - off, static_cast<int>(g_mods.size()));
		if (g_skippedScripted || g_skippedKeyword)
			ig::igTextDisabled("Never dropped: %d items with scripts (devices, quest items), %d by keyword.", g_skippedScripted, g_skippedKeyword);
		ig::igSetNextItemWidth(260.0f);
		ig::igInputTextWithHint("##filter", "Filter by plugin name", g_filter, sizeof(g_filter), 0, nullptr, nullptr);
		auto filter = util::Lower(g_filter);
		auto visible = [&](const Mod& m) { return filter.empty() || m.key.find(filter) != std::string::npos; };
		std::vector<std::pair<std::size_t, bool>> changes;
		ig::igSameLine(0.0f, -1.0f);
		if (ig::igButton("All on", ig::ImVec2{ 0, 0 }))
			for (std::size_t i = 0; i < g_mods.size(); ++i) if (visible(g_mods[i])) changes.emplace_back(i, true);
		ig::igSameLine(0.0f, -1.0f);
		if (ig::igButton("All off", ig::ImVec2{ 0, 0 }))
			for (std::size_t i = 0; i < g_mods.size(); ++i) if (visible(g_mods[i])) changes.emplace_back(i, false);
		ig::igSameLine(0.0f, -1.0f);
		if (ig::igButton("Defaults", ig::ImVec2{ 0, 0 })) {
			for (std::size_t i = 0; i < g_mods.size(); ++i) if (visible(g_mods[i])) changes.emplace_back(i, g_mods[i].defOn);
			if (filter.empty()) {
				S = SDef;
				dirty = true;
			}
		}

		constexpr int flags = ig::kTableRowBg | ig::kTableBordersInnerV | ig::kTableBordersOuter | ig::kTableScrollY | ig::kTableResizable;
		if (ig::igBeginTable("mods", 5, flags, ig::ImVec2{ 0.0f, 380.0f }, 0.0f)) {
			ig::igTableSetupScrollFreeze(0, 1);
			ig::igTableSetupColumn("Drops", ig::kColWidthFixed, 50.0f, 0);
			ig::igTableSetupColumn("Plugin", ig::kColWidthStretch, 1.0f, 0);
			ig::igTableSetupColumn("Women", ig::kColWidthFixed, 60.0f, 0);
			ig::igTableSetupColumn("Men", ig::kColWidthFixed, 60.0f, 0);
			ig::igTableSetupColumn("Weapons", ig::kColWidthFixed, 65.0f, 0);
			ig::igTableHeadersRow();
			for (std::size_t i = 0; i < g_mods.size(); ++i) {
				auto& m = g_mods[i];
				if (!visible(m)) continue;
				ig::igTableNextRow(0, 0.0f);
				ig::igPushID_Int(static_cast<int>(i));
				ig::igTableNextColumn();
				bool v = m.on;
				if (ig::igCheckbox("##on", &v)) changes.emplace_back(i, v);
				ig::igTableNextColumn();
				ig::igTextUnformatted(m.name.c_str(), nullptr);
				ig::igTableNextColumn();
				ig::igText("%d", static_cast<int>(m.female.size()));
				ig::igTableNextColumn();
				ig::igText("%d", static_cast<int>(m.male.size()));
				ig::igTableNextColumn();
				ig::igText("%d", static_cast<int>(m.weapons.size()));
				ig::igPopID();
			}
			ig::igEndTable();
		}
		if (!changes.empty()) {
			SetMods(changes);
			dirty = true;
		}
		if (dirty) SaveUser();
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type != SKSE::MessagingInterface::kDataLoaded)
			return;
		{
			std::lock_guard l(g_lock);
			LoadConfig();
			BuildPool();
			g_ready = true;
		}
		RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink<RE::TESDeathEvent>(&g_sink);
		if (ig::AddPage("Mod Gear Drops/Drops", Render))
			SKSE::log::info("page added");
		else
			SKSE::log::warn("SKSE Menu Framework not found: no page (the saved choices still apply)");
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, false);
	util::SetupLog("ModGearDrops");
	SKSE::log::info("Mod Gear Drops 1.0.0");
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
