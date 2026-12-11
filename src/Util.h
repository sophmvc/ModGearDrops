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
#include <filesystem>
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
}
