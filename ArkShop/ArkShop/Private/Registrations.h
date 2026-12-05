#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <stdexcept>
#include <vector>

#include <API/Ark/Ark.h>

namespace ArkShop::Registrations
{
	inline std::vector<std::function<bool()>> cleanup;
	inline std::atomic<bool> active{false};

	inline bool IsActive() noexcept { return active.load(); }
	inline void SetActive(bool value) noexcept { active.store(value); }
	inline bool HasPendingCleanup() noexcept { return !cleanup.empty(); }

	template <auto Add, auto Remove, typename Callback>
	void Command(const FString& name, Callback callback)
	{
		cleanup.emplace_back([name] { return (AsaApi::GetCommands().*Remove)(name); });
		try
		{
			(AsaApi::GetCommands().*Add)(name, callback);
		}
		catch (...)
		{
			cleanup.pop_back();
			throw;
		}
	}

	inline void Chat(const FString& name, auto callback)
	{
		Command<&AsaApi::ICommands::AddChatCommand, &AsaApi::ICommands::RemoveChatCommand>(name, callback);
	}

	inline void Console(const FString& name, auto callback)
	{
		Command<&AsaApi::ICommands::AddConsoleCommand, &AsaApi::ICommands::RemoveConsoleCommand>(name, callback);
	}

	inline void Rcon(const FString& name, auto callback)
	{
		Command<&AsaApi::ICommands::AddRconCommand, &AsaApi::ICommands::RemoveRconCommand>(name, callback);
	}

	inline void Timer(const FString& name, auto callback)
	{
		Command<&AsaApi::ICommands::AddOnTimerCallback, &AsaApi::ICommands::RemoveOnTimerCallback>(name, [callback]
		{
			if (IsActive())
				callback();
		});
	}

	template <typename T>
	void Hook(const std::string& name, LPVOID detour, T** original)
	{
		cleanup.emplace_back([name, detour]
		{
			if (AsaApi::GetHooks().DisableHook(name, detour))
				return true;

			Log::GetLog()->error("ArkShop couldn't remove hook {}", name);
			return false;
		});
		try
		{
			if (!AsaApi::GetHooks().SetHook(name, detour, original))
				throw std::runtime_error("couldn't install hook " + name);
		}
		catch (...)
		{
			cleanup.pop_back();
			throw;
		}
	}

	inline bool Clear() noexcept
	{
		for (auto index = cleanup.size(); index != 0;)
		{
			--index;
			try
			{
				if (cleanup[index]())
					cleanup.erase(cleanup.begin() + index);
			}
			catch (...)
			{
				// Keep the registration for a later attempt and continue removing the rest.
			}
		}
		return cleanup.empty();
	}
}
