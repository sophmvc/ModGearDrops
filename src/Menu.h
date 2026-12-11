// Mod Gear Drops - Copyright (C) 2026 stonicat
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
// option) any later version. It is distributed WITHOUT ANY WARRANTY; see LICENSE for details.
// Menu.h - the few Dear ImGui calls this plugin makes, taken at run time from SKSE Menu Framework's exports (cimgui
// names), so the plugin needs no ImGui of its own and still loads without the framework (just no page then).
#pragma once
#include "SKSE/SKSE.h"  // (no <Windows.h>: its macros break CommonLib headers; the PCH has what we need)
#include <cstddef>

namespace ig
{
	struct ImVec2
	{
		float x, y;
	};

#define IGFUNCS(X)                                                                                  \
	X(bool, igCheckbox, const char*, bool*)                                                         \
	X(bool, igButton, const char*, ImVec2)                                                          \
	X(bool, igSliderInt, const char*, int*, int, int, const char*, int)                             \
	X(bool, igCombo_Str, const char*, int*, const char*, int)                                       \
	X(bool, igInputTextWithHint, const char*, const char*, char*, std::size_t, int, void*, void*)   \
	X(bool, igIsItemDeactivatedAfterEdit)                                                           \
	X(void, igSameLine, float, float)                                                               \
	X(void, igSeparatorText, const char*)                                                           \
	X(void, igTextWrapped, const char*, ...)                                                        \
	X(void, igTextDisabled, const char*, ...)                                                       \
	X(void, igText, const char*, ...)                                                               \
	X(void, igTextUnformatted, const char*, const char*)                                            \
	X(void, igPushID_Int, int)                                                                      \
	X(void, igPopID)                                                                                \
	X(void, igSetNextItemWidth, float)                                                              \
	X(bool, igBeginTable, const char*, int, int, ImVec2, float)                                     \
	X(void, igEndTable)                                                                             \
	X(void, igTableSetupColumn, const char*, int, float, unsigned int)                              \
	X(void, igTableSetupScrollFreeze, int, int)                                                     \
	X(void, igTableHeadersRow)                                                                      \
	X(void, igTableNextRow, int, float)                                                             \
	X(bool, igTableNextColumn)

#define IG_DECL(ret, name, ...)            \
	using name##_t = ret (*)(__VA_ARGS__); \
	inline name##_t name = nullptr;
	IGFUNCS(IG_DECL)
#undef IG_DECL

	using RenderFunction = void(__stdcall*)();
	using AddSectionItem_t = void (*)(const char*, RenderFunction);

	// ImGui flag values (stable across 1.89 - 1.91)
	constexpr int kSliderAlwaysClamp = 0x10;
	constexpr int kTableResizable = 1 << 0;
	constexpr int kTableRowBg = 1 << 6;
	constexpr int kTableBordersInnerV = 1 << 9;
	constexpr int kTableBordersOuter = (1 << 8) | (1 << 10);
	constexpr int kTableScrollY = 1 << 25;
	constexpr int kColWidthStretch = 1 << 3;
	constexpr int kColWidthFixed = 1 << 4;

	// true when the page could be added
	inline bool AddPage(const char* path, RenderFunction fn)
	{
		HMODULE m = GetModuleHandleW(L"SKSEMenuFramework.dll");
		if (!m)
			return false;
		auto add = reinterpret_cast<AddSectionItem_t>(GetProcAddress(m, "AddSectionItem"));
		if (!add)
			return false;
		bool ok = true;
#define IG_GET(ret, name, ...)                                   \
	name = reinterpret_cast<name##_t>(GetProcAddress(m, #name)); \
	if (!name)                                                   \
		ok = false;
		IGFUNCS(IG_GET)
#undef IG_GET
		if (!ok)
			return false;
		add(path, fn);
		return true;
	}
}
