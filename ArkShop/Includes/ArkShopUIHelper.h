/*
 * Public API for ArkShopUI
 * Copyright (C) Lethal Plugins - All Rights Reserved
 * Unauthorized copying/distribution of these files, via any medium is strictly prohibited
 * Proprietary and confidential
 * Written by Lethal <www.lethalplugins.com>, April 2024
 */
#pragma once

#include <API/ARK/Ark.h>

// Own macro: redefining the server API's export macro here would change every API header included after this one.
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

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "RequestUI")));
		if (addr == nullptr)
			return false;

		return addr(eos_id);
	}

	inline ARKSHOPUI_API bool CanUseMod(const FString& eos_id)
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

	inline ARKSHOPUI_API bool Reload()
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

	inline ARKSHOPUI_API bool UpdatePoints(const FString& eos_id, int points)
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

	inline ARKSHOPUI_API bool PlayerKits(const FString& eos_id, FString kitdata)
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

	inline ARKSHOPUI_API void EnsureBuff(const FString& eos_id)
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