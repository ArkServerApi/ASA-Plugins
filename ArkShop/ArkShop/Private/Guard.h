#pragma once

#include <exception>
#include <type_traits>

#include "Registrations.h"

namespace ArkShop::Guard
{
	namespace Detail
	{
		template <auto Fn>
		struct Wrapper;

		template <typename R, typename... Args, R (*Fn)(Args...)>
		struct Wrapper<Fn>
		{
			static R Call(Args... args)
			{
				if (Registrations::IsActive())
				{
					try
					{
						return Fn(args...);
					}
					catch (const std::exception& exception)
					{
						Log::GetLog()->error("Unexpected error, the command was stopped: {}", exception.what());
					}
					catch (...)
					{
						Log::GetLog()->error("Unexpected error, the command was stopped");
					}
				}

				if constexpr (!std::is_void_v<R>)
					return R{};
			}
		};
	} // namespace Detail

	/**
	 * \brief A callback with the same signature as Fn that catches anything Fn throws.
	 *
	 * The API calls chat, console and RCON callbacks without a try/catch, so an exception
	 * escaping one (a config value of the wrong type, a bad format string) ends the server.
	 * Register commands as Guard::Wrap<&Callback>.
	 */
	template <auto Fn>
	inline constexpr auto Wrap = &Detail::Wrapper<Fn>::Call;
} // namespace ArkShop::Guard
