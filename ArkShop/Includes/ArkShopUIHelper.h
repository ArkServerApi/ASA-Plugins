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
#define ARK_API __declspec(dllexport)
#else
#define ARK_API
#endif

namespace ArkShopUI
{
	inline ARK_API bool RequestUI(const FString& eos_id)
	{
		using T = bool (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "RequestUI")));
		if (addr == nullptr)
			return false;

		return addr(eos_id);
	}

	inline ARK_API bool CanUseMod(const FString& eos_id)
	{
		using T = bool (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "CanUseMod")));
		if (addr == nullptr)
			return false;

		return addr(eos_id);
	}

	inline ARK_API bool Reload()
	{
		using T = bool (*) ();

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "Reload")));
		if (addr == nullptr)
			return false;

		return addr();
	}

	inline ARK_API bool UpdatePoints(const FString& eos_id, int points)
	{
		using T = bool (*) (const FString&, int);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "UpdatePoints")));
		if (addr == nullptr)
			return false;

		return addr(eos_id, points);
	}

	inline ARK_API bool PlayerKits(const FString& eos_id, FString kitdata)
	{
		using T = bool (*) (const FString&, FString);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "PlayerKits")));
		if (addr == nullptr)
			return false;

		return addr(eos_id, kitdata);
	}

	inline ARK_API void EnsureBuff(const FString& eos_id)
	{
		using T = void (*) (const FString&);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "EnsureBuff")));
		if (addr == nullptr)
			return;

		return addr(eos_id);
	}
}