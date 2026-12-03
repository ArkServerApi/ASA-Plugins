/*
 * Public API for ArkShopUI
 * Copyright (C) Lethal Plugins - All Rights Reserved
 * Unauthorized copying/distribution of these files, via any medium is strictly prohibited
 * Proprietary and confidential
 * Written by Lethal <www.lethalplugins.com>, April 2024
 */
#pragma once

#include <API/ARK/Ark.h>

#ifdef ArkShopUI_EXPORTS
#define ARKSHOPUI_API __declspec(dllexport)
#else
#define ARKSHOPUI_API
#endif

namespace ArkShopUI
{
	inline ARKSHOPUI_API bool RequestUI(const FString& eos_id)
	{
		using T = bool (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = (T)GetProcAddress(hmodule, "RequestUI");

		return addr(eos_id);
	}

	inline ARKSHOPUI_API bool CanUseMod(const FString& eos_id)
	{
		using T = bool (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = (T)GetProcAddress(hmodule, "CanUseMod");

		return addr(eos_id);
	}

	inline ARKSHOPUI_API bool Reload()
	{
		using T = bool (*) ();

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = (T)GetProcAddress(hmodule, "Reload");

		return addr();
	}

	inline ARKSHOPUI_API bool UpdatePoints(const FString& eos_id, int points)
	{
		using T = bool (*) (const FString&, int);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = (T)GetProcAddress(hmodule, "UpdatePoints");

		return addr(eos_id, points);
	}

	inline ARKSHOPUI_API bool PlayerKits(const FString& eos_id, FString kitdata)
	{
		using T = bool (*) (const FString&, FString);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = (T)GetProcAddress(hmodule, "PlayerKits");

		return addr(eos_id, kitdata);
	}

	inline ARKSHOPUI_API void EnsureBuff(const FString& eos_id)
	{
		using T = void (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return;

		T addr = (T)GetProcAddress(hmodule, "EnsureBuff");

		return addr(eos_id);
	}
}