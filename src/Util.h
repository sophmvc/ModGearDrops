// Mod Gear Drops - Copyright (C) 2026 stonicat
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
// option) any later version. It is distributed WITHOUT ANY WARRANTY; see LICENSE for details.
// Util.h - small helpers shared by Forge Declutter and Mod Gear Drops
#pragma once
#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"
#include <nlohmann/json.hpp>
#include <spdlog/sinks/basic_file_sink.h>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_set>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace util
{
	inline std::string Lower(std::string_view s)
	{
		std::string r(s);
		for (auto& c : r)
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
		return r;
	}

	// glob on lower-case text: * any run, ? any one character
	inline bool Glob(std::string_view p, std::string_view t)
	{
		std::size_t pi = 0, ti = 0, star = std::string_view::npos, mark = 0;
		while (ti < t.size()) {
			if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
				++pi, ++ti;
			} else if (pi < p.size() && p[pi] == '*') {
				star = pi++, mark = ti;
			} else if (star != std::string_view::npos) {
				pi = star + 1, ti = ++mark;
			} else
				return false;
		}
		while (pi < p.size() && p[pi] == '*')
			++pi;
		return pi == p.size();
	}

	inline bool AnyGlob(const std::vector<std::string>& pats, std::string_view t)
	{
		for (auto& p : pats)
			if (Glob(p, t))
				return true;
		return false;
	}

	// the plugin that first defines the form ("" for forms made at run time)
	inline std::string FileOf(const RE::TESForm* f)
	{
		auto* file = f ? f->GetFile(0) : nullptr;
		return file ? std::string(file->GetFilename()) : std::string();
	}

	inline std::vector<std::string> LowerList(const nlohmann::json& j, const char* key)
	{
		std::vector<std::string> r;
		if (j.is_object() && j.contains(key) && j[key].is_array())
			for (auto& x : j[key])
				if (x.is_string())
					r.push_back(Lower(x.get<std::string>()));
		return r;
	}

	inline nlohmann::json ReadJson(const std::filesystem::path& p)
	{
		std::ifstream f(p);
		if (!f)
			return {};
		try {
			return nlohmann::json::parse(f, nullptr, true, true);
		} catch (const std::exception& e) {
			SKSE::log::warn("{}: not read ({})", p.string(), e.what());
			return {};
		}
	}

	// the player's own file: one that does not parse is set aside as .bad (logged), so the next save does not
	// silently replace every choice in it with the one just made
	inline nlohmann::json ReadUserJson(const std::filesystem::path& p)
	{
		std::error_code ec;
		if (!std::filesystem::exists(p, ec))
			return {};
		auto j = ReadJson(p);
		if (!j.is_object()) {
			auto bad = p;
			bad += ".bad";
			std::filesystem::rename(p, bad, ec);
			SKSE::log::error("{} is not valid JSON: moved to {}; starting from the defaults", p.string(), bad.string());
			return {};
		}
		return j;
	}

	inline void WriteJson(const std::filesystem::path& p, const nlohmann::json& j)
	{
		auto tmp = p;
		tmp += ".tmp";
		{
			std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
			if (!f) {
				SKSE::log::warn("{}: cannot write", p.string());
				return;
			}
			f << j.dump(2);
		}
		std::error_code ec;
		std::filesystem::rename(tmp, p, ec);
		if (ec)
			SKSE::log::warn("{}: not saved ({})", p.string(), ec.message());
	}

	// "Plugin.esp|0x123" or "Plugin.esp|123" (hex, file-local id)
	template <class T>
	T* Resolve(std::string_view s)
	{
		auto bar = s.find('|');
		if (bar == std::string_view::npos)
			return nullptr;
		std::string file(s.substr(0, bar));
		std::string id(s.substr(bar + 1));
		try {
			auto local = static_cast<RE::FormID>(std::stoul(id, nullptr, 16));
			return RE::TESDataHandler::GetSingleton()->LookupForm<T>(local, file);
		} catch (...) {
			return nullptr;
		}
	}

	inline void SetupLog(const char* name)
	{
		auto dir = SKSE::log::log_directory();
		if (!dir)
			return;
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / (std::string(name) + ".log")).string(), true);
		auto log = std::make_shared<spdlog::logger>("log", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	// ---------------------------------------------------------------- items that carry scripts
	// The game keeps no flag for that at run time, so each active plugin's WEAP / ARMO / AMMO groups are read once from disk:
	// any record (original or override) with a VMAD marks the item. Compressed records are skipped (official masters
	// only, in practice, and their items are not in the pool anyway).
	inline std::unordered_set<RE::FormID> ScanScripted(const std::vector<std::string>& official)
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
				if (gtype != 0 || (std::memcmp(hdr + 8, "ARMO", 4) != 0 && std::memcmp(hdr + 8, "WEAP", 4) != 0 && std::memcmp(hdr + 8, "AMMO", 4) != 0)) {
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
			if (!AnyGlob(official, Lower(file)))
				SKSE::log::warn("{}: {} compressed armor / weapon records not checked for scripts", file, n);
		return out;
	}

}
