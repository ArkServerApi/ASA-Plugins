#include <Kits.h>

#include <DBHelper.h>
#include <Permissions.h>
#include <Points.h>

#include "ArkShop.h"
#include "Guard.h"
#include "ShopLog.h"
#include "ArkShopUIHelper.h"
#include "Tools.h"

namespace ArkShop::Kits
{
	DECLARE_HOOK(AShooterCharacter_AuthPostSpawnInit, void, AShooterCharacter*);

	/**
	 * \brief The Kits section of the config, or an empty object if it is missing. Never copies it.
	 */
	const nlohmann::json& KitsConfig()
	{
		static const nlohmann::json empty = nlohmann::json::object();

		const auto iter = config.find("Kits");
		return iter != config.end() && iter->is_object() ? *iter : empty;
	}

	/**
	 * \brief The config entry of a kit, or nullptr if there is none
	 */
	const nlohmann::json* FindKitConfig(const std::string& kit_name)
	{
		const auto& kits = KitsConfig();

		const auto iter = kits.find(kit_name);
		return iter != kits.end() && iter->is_object() ? &*iter : nullptr;
	}

	bool HasEntries(const nlohmann::json& kit_entry, const char* key)
	{
		const auto iter = kit_entry.find(key);
		return iter != kit_entry.end() && iter->is_array() && !iter->empty();
	}

	/**
	 * \brief True when a kit has no Items, Dinos or Commands, so redeeming it would give nothing
	 */
	bool KitGivesNothing(const nlohmann::json& kit_entry)
	{
		return !HasEntries(kit_entry, "Items") && !HasEntries(kit_entry, "Dinos") && !HasEntries(kit_entry, "Commands");
	}

	void WarnEmptyKits()
	{
		// Iterator loop: the json.hpp ArkShop builds with has no structured bindings for items()
		const auto& kits = KitsConfig();
		for (auto iter = kits.begin(); iter != kits.end(); ++iter)
		{
			if (iter->is_object() && KitGivesNothing(*iter))
				Log::GetLog()->warn("Kit '{}' has nothing to give (no Items, Dinos or Commands); buying and redeeming it give ConfigError", iter.key());
		}
	}

	/**
	 * \brief Returns kits info of specific player, or nullopt if it couldn't be read.
	 *
	 * A failed read must never be saved back: kits missing from the saved data fall back to
	 * DefaultAmount, so saving an empty object would hand used kits back to the player.
	 */
	std::optional<nlohmann::json> GetPlayerKitsConfig(const FString& eos_id)
	{
		if (!database)
			return std::nullopt;

		const auto kits_config = database->GetPlayerKits(eos_id);
		if (!kits_config)
			return std::nullopt;

		// std::in_place: json's templated conversion operator makes a plain conversion to optional<json> ambiguous
		if (kits_config->empty())
			return std::optional<nlohmann::json>(std::in_place, nlohmann::json::object());

		try
		{
			auto conf = nlohmann::json::parse(*kits_config);
			if (conf.is_object())
				return std::optional<nlohmann::json>(std::in_place, std::move(conf));

			Log::GetLog()->error("({} {}) The kit data of {} is not a JSON object", __FILE__, __FUNCTION__, eos_id.ToString());
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Couldn't parse the kit data of {}: {}", __FILE__, __FUNCTION__, eos_id.ToString(), exception.what());
		}

		return std::nullopt;
	}

	/**
	 * \brief Kit count from the player's saved data, or the kit's DefaultAmount if the player has no entry for it
	 */
	int StoredKitAmount(const nlohmann::json& player_kits, const std::string& kit_name)
	{
		const auto stored = player_kits.find(kit_name);
		if (stored != player_kits.end())
		{
			if (!stored->is_object())
				return 0;

			const auto amount = stored->find("Amount");
			return amount != stored->end() && amount->is_number_integer() ? amount->get<int>() : 0;
		}

		const auto* kit_entry = FindKitConfig(kit_name);
		return kit_entry ? kit_entry->value("DefaultAmount", 0) : 0;
	}

	/**
	 * \brief Saves kits info of specific player
	 */
	bool SaveConfig(const std::string& dump, const FString& eos_id)
	{
		return database && database->UpdatePlayerKits(eos_id, dump);
	}

	/**
	 * \brief Sends the player's kit data to ArkShopUI, if the player uses it
	 */
	void SendKitsToUI(const FString& eos_id, const std::optional<std::string>& kits_data = std::nullopt)
	{
		if (!database || !AsaApi::Tools::IsPluginLoaded("ArkShopUI") || !ArkShopUI::CanUseMod(eos_id))
			return;

		const auto data = kits_data ? kits_data : database->GetPlayerKits(eos_id);
		if (data)
			ArkShopUI::PlayerKits(eos_id, FString(*data));
	}

	/**
	 * \brief Message for a player whose kit data couldn't be read
	 */
	FString KitDataErrorText()
	{
		return GetText("KitDataError", "<RichColor Color=\"1, 0, 0, 1\">Your kit data couldn't be read. Please tell an admin.</>");
	}

	/**
	 * \brief Checks if kit exists in server config
	 */
	bool IsKitExists(const FString& kit_name)
	{
		return FindKitConfig(kit_name.ToString()) != nullptr;
	}

	/**
	 * \brief Adds or reduces kits of the specific player
	 */
	/**
	 * \brief Changes a kit count in kit data already read. Does not save.
	 */
	bool ApplyKitChange(nlohmann::json& player_kits, const std::string& kit_name, int amount, const FString& eos_id)
	{
		// A kit the player has no entry for must exist in the config
		if (player_kits.find(kit_name) == player_kits.end() && FindKitConfig(kit_name) == nullptr)
		{
			return false;
		}

		// 64-bit, so a large amount (admin command or RCON) can't wrap around
		const long long new_amount = static_cast<long long>(StoredKitAmount(player_kits, kit_name)) + amount;
		if (new_amount > INT_MAX)
		{
			Log::GetLog()->warn("({} {}) Kit '{}' of {} would exceed {}; not changed", __FILE__, __FUNCTION__, kit_name, eos_id.ToString(), INT_MAX);
			return false;
		}

		auto& kit_json_entry = player_kits[kit_name];
		if (!kit_json_entry.is_object())
			kit_json_entry = nlohmann::json::object();

		kit_json_entry["Amount"] = new_amount >= 0 ? static_cast<int>(new_amount) : 0;
		return true;
	}

	/**
	 * \brief Saves the player's kit data and sends it to ArkShopUI
	 */
	bool SavePlayerKits(const nlohmann::json& player_kits, const FString& eos_id)
	{
		const std::string dump = player_kits.dump();
		if (!SaveConfig(dump, eos_id))
			return false;

		SendKitsToUI(eos_id, dump);
		return true;
	}

	bool ChangeKitAmount(const FString& kit_name, int amount, const FString& eos_id, int senderPlatform)
	{
		if (amount == 0)
		{
			// We got nothing to change
			return true;
		}

		const std::string kit_name_str = kit_name.ToString();

		// Kits json config
		auto player_kit_json = GetPlayerKitsConfig(eos_id);
		if (!player_kit_json)
		{
			Log::GetLog()->error("({} {}) Kit data of {} couldn't be read; '{}' not changed", __FILE__, __FUNCTION__, eos_id.ToString(), kit_name_str);
			return false;
		}

		return ApplyKitChange(*player_kit_json, kit_name_str, amount, eos_id) && SavePlayerKits(*player_kit_json, eos_id);
	}

	bool ChangeKitAmount(const FString& kit_name, int amount, const FString& eos_id)
	{
		// Exported, so nothing may throw into the calling plugin
		try
		{
			return ChangeKitAmount(kit_name, amount, eos_id, 0);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	/**
	* \brief Checks if player has permissions to use this kit
	*/
	bool CanUseKitUnguarded(AShooterPlayerController* player_controller, const FString& eos_id, const FString& kit_name)
	{
		if (player_controller == nullptr || AsaApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return false;
		}

		const auto* kit_config = FindKitConfig(kit_name.ToString());
		if (kit_config == nullptr)
		{
			return false;
		}

		const auto& kit_entry = *kit_config;

		const int min_level = kit_entry.value("MinLevel", 1);
		const int max_level = kit_entry.value("MaxLevel", 999);

		auto* primal_character = static_cast<APrimalCharacter*>(player_controller->GetPlayerCharacter());
		if (primal_character == nullptr)
		{
			return false;
		}

		UPrimalCharacterStatusComponent* char_component = primal_character->MyCharacterStatusComponentField();
		if (char_component == nullptr)
		{
			return false;
		}

		const int level = char_component->BaseCharacterLevelField() + char_component->ExtraCharacterLevelField();
		if (level < min_level || level > max_level)
		{
			return false;
		}

		const std::string permissions = kit_entry.value("Permissions", "");
		if (permissions.empty())
		{
			return true;
		}

		const FString fpermissions(permissions);

		TArray<FString> groups;
		fpermissions.ParseIntoArray(groups, L",", true);

		for (const auto& group : groups)
		{
			if (Permissions::IsPlayerInGroup(eos_id, group))
			{
				return true;
			}
		}

		return false;
	}

	bool CanUseKit(AShooterPlayerController* player_controller, const FString& eos_id, const FString& kit_name)
	{
		// Exported, so nothing may throw into the calling plugin
		try
		{
			return CanUseKitUnguarded(player_controller, eos_id, kit_name);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Kit '{}': {}", __FILE__, __FUNCTION__, kit_name.ToString(), exception.what());
			return false;
		}
	}

	struct KitDino
	{
		int level = 1;
		bool neutered = false;
		std::string gender;
		std::string saddle_blueprint;
		std::string blueprint;
		bool prevent_cryo = false;
		int stryder_head = -1;
		int stryder_chest = -1;
		nlohmann::json gacha_resources;
	};

	struct PreparedKit
	{
		std::vector<ItemSpec> items;
		std::vector<KitDino> dinos;
		std::vector<ShopCommand> commands;
	};

	/**
	 * \brief Reads everything a kit gives before the kit is taken.
	 *
	 * A config value of the wrong type or a command that can't be formatted then refuses the kit,
	 * instead of throwing halfway through giving it, after the kit was already used.
	 */
	bool PrepareKit(AShooterPlayerController* player_controller, const FString& eos_id, const std::string& kit_name,
		const nlohmann::json& kit_entry, PreparedKit& out)
	{
		if (KitGivesNothing(kit_entry))
		{
			Log::GetLog()->error("({} {}) Kit '{}' has nothing to give (no Items, Dinos or Commands)", __FILE__, __FUNCTION__, kit_name);
			return false;
		}

		try
		{
			for (const auto& item : kit_entry.value("Items", nlohmann::json::array()))
			{
				out.items.push_back(ReadItemSpec(item));
			}

			for (const auto& dino : kit_entry.value("Dinos", nlohmann::json::array()))
			{
				KitDino kit_dino;
				kit_dino.level = dino.value("Level", 1);
				kit_dino.neutered = dino.value("Neutered", false);
				kit_dino.gender = dino.value("Gender", "random");
				kit_dino.saddle_blueprint = dino.value("SaddleBlueprint", "");
				kit_dino.blueprint = dino.value("Blueprint", "");
				kit_dino.prevent_cryo = dino.value("PreventCryo", false);
				kit_dino.stryder_head = dino.value("StryderHead", -1);
				kit_dino.stryder_chest = dino.value("StryderChest", -1);
				kit_dino.gacha_resources = dino.value("GachaResources", nlohmann::json());
				out.dinos.push_back(std::move(kit_dino));
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Kit '{}' has an invalid entry: {}", __FILE__, __FUNCTION__, kit_name, exception.what());
			return false;
		}

		return BuildCommands(player_controller, eos_id, kit_entry.value("Commands", nlohmann::json::array()), out.commands);
	}

	/**
	 * \brief Gives a kit read by PrepareKit
	 */
	void GiveKit(AShooterPlayerController* player_controller, const PreparedKit& kit)
	{
		// Give items
		for (const auto& item : kit.items)
		{
			FString fblueprint = item.blueprint;

			TArray<UPrimalItem*> out_items;
			player_controller->GiveItem(&out_items, &fblueprint, item.amount, item.quality, item.force_blueprint, false, 0);
			ApplyItemStats(out_items, item.armor, item.durability, item.damage);
		}

		// Give dinos
		for (const auto& dino : kit.dinos)
		{
			ArkShop::GiveDino(player_controller, dino.level, dino.neutered, dino.gender, dino.blueprint, dino.saddle_blueprint,
				dino.prevent_cryo, dino.stryder_head, dino.stryder_chest, dino.gacha_resources);
		}

		// Give commands
		RunCommands(player_controller, kit.commands);
	}

	/**
	 * \brief Redeem the kit for the specific player
	 */
	void RedeemKit(AShooterPlayerController* player_controller, const FString& kit_name, bool should_log, bool from_spawn, int senderPlatform)
	{
		if (AsaApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return;
		}

		const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player_controller);

		if (DBHelper::IsPlayerExists(eos_id))
		{
			if (!CanUseKit(player_controller, eos_id, kit_name))
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("NoPermissionsKit"));
				return;
			}

			if (player_controller->GetPlayerInventory() && player_controller->GetPlayerInventory()->IsAtMaxInventoryItems())
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("InventoryIsFull"));
				return;
			}

			const auto* kit_config = FindKitConfig(kit_name.ToString());
			if (kit_config == nullptr)
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("WrongId"));
				return;
			}

			const auto& kit_entry = *kit_config;

			if (!from_spawn && kit_entry.value("OnlyFromSpawn", false))
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("OnlyOnSpawnKit"));
				return;
			}

			// One read and one write per redemption
			auto player_kit_json = GetPlayerKitsConfig(eos_id);
			if (!player_kit_json)
			{
				if (should_log)
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *KitDataErrorText());
				return;
			}

			const std::string kit_name_str = kit_name.ToString();
			const int kit_amount = StoredKitAmount(*player_kit_json, kit_name_str);

			PreparedKit prepared_kit;
			if (kit_amount > 0 && !PrepareKit(player_controller, eos_id, kit_name_str, kit_entry, prepared_kit))
			{
				if (should_log)
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
				return;
			}

			if (kit_amount > 0
				&& ApplyKitChange(*player_kit_json, kit_name_str, -1, eos_id)
				&& SavePlayerKits(*player_kit_json, eos_id))
			{
				GiveKit(player_controller, prepared_kit);

				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("KitsLeft"), kit_amount - 1, *kit_name);

				// Log
				if (should_log)
				{
					const std::wstring log = fmt::format(TEXT("[{}] {}({}) Used kit '{}'"),
						*ArkShop::SetMapName(),
						*AsaApi::IApiUtils::GetSteamName(player_controller), eos_id.ToString(),
						*kit_name);

					ShopLog::GetLog()->info(AsaApi::Tools::Utf8Encode(log));
					ArkShop::PostToDiscord(log);
				}
			}
			else if (should_log)
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("NoKitsLeft"), *kit_name);
			}
		}
	}

	/**
	 * \brief Lists all available kits using notification
	 */
	void ListKits(AShooterPlayerController* player_controller)
	{
		const float display_time = ConfigSection(config, "General").value("ShopDisplayTime", 15.0f);
		const float text_size = ConfigSection(config, "General").value("ShopTextSize", 1.3f);

		const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player_controller);

		// Read the player's kits once, not once per configured kit
		const auto player_kit_json = GetPlayerKitsConfig(eos_id);
		if (!player_kit_json)
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *KitDataErrorText());
			return;
		}

		FString kits_str = "";

		const auto& kits_map = KitsConfig();
		for (auto iter = kits_map.begin(); iter != kits_map.end(); ++iter)
		{
			const std::string kit_name_str = iter.key();
			const FString kit_name(kit_name_str.c_str());

			const auto& iter_value = iter.value();

			const int price = iter_value.value("Price", -1);

			if (const int amount = StoredKitAmount(*player_kit_json, kit_name_str);
				(amount > 0 || price != -1) && CanUseKit(player_controller, eos_id, kit_name))
			{
				const std::wstring description = AsaApi::Tools::Utf8Decode(
					iter_value.value("Description", "No description"));

				std::wstring price_str = price != -1 ? fmt::format(*GetText("KitsListPrice"), price) : L"";

				kits_str += FString::Format(*GetText("KitsListFormat"), *kit_name, description, amount, price_str);
			}
		}

		if (kits_str.IsEmpty())
		{
			kits_str = GetText("NoKits");
		}

		const FString kits_list_str = FString::Format(TEXT("{}\n{}\n{}"), *GetText("AvailableKits"), *kits_str,
			*GetText("KitUsage"));

		AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
			*kits_list_str);
	}

	void InitKitData(const FString& eos_id, int senderPlatform)
	{
		//Kits json config
		auto player_kit_json = GetPlayerKitsConfig(eos_id);
		if (!player_kit_json)
		{
			// Never save over data that couldn't be read
			Log::GetLog()->error("({} {}) Kit data of {} couldn't be read; not initialised", __FILE__, __FUNCTION__, eos_id.ToString());
			return;
		}

		// Write an entry for every configured kit the player has no entry for yet. Only save if something changed.
		bool changed = false;

		const auto& kits_map = KitsConfig();
		for (auto iter = kits_map.begin(); iter != kits_map.end(); ++iter)
		{
			const std::string kit_name_str = iter.key();

			const int stored_amount = StoredKitAmount(*player_kit_json, kit_name_str);
			const int new_amount = stored_amount >= 0 ? stored_amount : 0;

			auto& kit_json_entry = (*player_kit_json)[kit_name_str];
			if (!kit_json_entry.is_object())
				kit_json_entry = nlohmann::json::object();

			const auto amount_iter = kit_json_entry.find("Amount");
			if (amount_iter == kit_json_entry.end() || !amount_iter->is_number_integer() || amount_iter->get<int>() != new_amount)
			{
				kit_json_entry["Amount"] = new_amount;
				changed = true;
			}
		}

		const std::string dump = player_kit_json->dump();
		if (changed && !SaveConfig(dump, eos_id))
			return;

		SendKitsToUI(eos_id, dump);
	}

	void InitKitData(const FString& eos_id)
	{
		InitKitData(eos_id, 0);
	}

	// Chat callbacks

	void Kit(AShooterPlayerController* player_controller, FString* message, int, int senderPlatform)
	{
		if (!IsStoreEnabled(player_controller))
			return;

		if (ShouldPreventStoreUse(player_controller))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			RedeemKit(player_controller, parsed[1], true, false, senderPlatform);
		}
		else
		{
			const FString& eos_id = AsaApi::GetApiUtils().GetEOSIDFromController(player_controller);
			if (!eos_id.IsEmpty() && AsaApi::Tools::IsPluginLoaded("ArkShopUI") && ArkShopUI::CanUseMod(eos_id))
			{
				SendKitsToUI(eos_id);
				return;
			}
			else
				ListKits(player_controller);
		}
	}

	void BuyKit(AShooterPlayerController* player_controller, FString* message, int, int senderPlatform)
	{
		if (AsaApi::IApiUtils::IsPlayerDead(player_controller))
			return;

		// Same checks as /buy and /kit
		if (!IsStoreEnabled(player_controller))
			return;

		if (ShouldPreventStoreUse(player_controller))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(2))
		{
			const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player_controller);

			if (DBHelper::IsPlayerExists(eos_id))
			{
				FString kit_name = parsed[1];
				std::string kit_name_str = kit_name.ToString();

				if (!CanUseKit(player_controller, eos_id, kit_name))
				{
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("CantBuyKit"));
					return;
				}

				int amount;

				try
				{
					amount = std::stoi(*parsed[2]);
				}
				catch (const std::exception& exception)
				{
					Log::GetLog()->warn("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
					return;
				}

				if (amount <= 0)
				{
					return;
				}

				if (!IsAmountAllowed(player_controller, amount))
				{
					return;
				}

				const auto* kit_config = FindKitConfig(kit_name_str);
				if (kit_config == nullptr)
				{
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("WrongId"));
					return;
				}

				const int price = kit_config->value("Price", 0);
				if (price == 0)
				{
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("CantBuyKit"));
					return;
				}

				// Refused before the points are taken
				if (KitGivesNothing(*kit_config))
				{
					Log::GetLog()->error("({} {}) Kit '{}' has nothing to give (no Items, Dinos or Commands)", __FILE__, __FUNCTION__, kit_name_str);
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
					return;
				}

				int final_price;
				if (!ArkShop::Tools::MultiplyAmount(price, amount, final_price) || final_price <= 0)
					return;

				if (Points::GetPoints(eos_id) >= final_price && Points::SpendPoints(final_price, eos_id))
				{
					if (!ChangeKitAmount(kit_name, amount, eos_id, senderPlatform))
					{
						// Kit data couldn't be read or saved: give the points back
						Points::RefundPoints(final_price, eos_id);
						AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("RefundError"));

						Log::GetLog()->error("({} {}) Couldn't add kit '{}' x{} to {}; refunded {} points", __FILE__, __FUNCTION__,
							kit_name_str, amount, eos_id.ToString(), final_price);
						return;
					}

					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("BoughtKit"), *kit_name);

					// Log
					const std::wstring log = fmt::format(TEXT("[{}] {}({}) Bought kit: '{}' Amount: {} Total Spent Points: {}"),
						*ArkShop::SetMapName(),
						*AsaApi::IApiUtils::GetSteamName(player_controller), eos_id.ToString(),
						*kit_name,
						amount,
						final_price);

					ShopLog::GetLog()->info(AsaApi::Tools::Utf8Encode(log));
					ArkShop::PostToDiscord(log);
				}
				else
				{
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("NoPoints"));
				}
			}
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BuyKitUsage"));
		}
	}

	bool ChangeKitAmountCbk(const FString& cmd, /*out param*/ FString* parsedEosId)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(3))
		{
			const FString kit_name = parsed[2];

			FString eos_id;
			int amount;

			try
			{
				eos_id = *parsed[1];
				if (parsedEosId != nullptr)
					*parsedEosId = eos_id;

				amount = std::stoi(*parsed[3]);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->warn("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
				return false;
			}

			if (DBHelper::IsPlayerExists(eos_id))
			{
				bool succeeded = ChangeKitAmount(kit_name, amount, eos_id, 0);
				if (succeeded)
				{
					const auto playerKits = GetPlayerKitsConfig(eos_id);
					const int total_amount = playerKits ? StoredKitAmount(*playerKits, kit_name.ToString()) : 0;
					FString receivedKitsText = GetText("ReceivedKits");
					if (receivedKitsText == "No message")
						receivedKitsText = "<RichColor Color=\"1, 1, 0, 1\">You received {0} kit(s): {1}! (Now you have: {2})</>";

					AShooterPlayerController* player_controller = AsaApi::GetApiUtils().FindPlayerFromEOSID(eos_id);
					if (player_controller != nullptr)
						AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*receivedKitsText, amount, *kit_name, total_amount);
				}

				return succeeded;
			}
		}

		return false;
	}

	// Console callbacks

	void ChangeKitAmountCmd(APlayerController* controller, FString* cmd, bool /*unused*/)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(controller);

		FString parsedEosId;

		const bool succeeded = ChangeKitAmountCbk(*cmd, &parsedEosId);
		if (succeeded)
		{
			if (!controller->GetEOSId().Equals(parsedEosId))
			{
				AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green,
					"Successfully changed kit amount");
			}
		}
		else
		{
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Couldn't change kit amount");
		}
	}

	void ResetKitsCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		TArray<FString> parsed;
		cmd->ParseIntoArray(parsed, L" ", true);

		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		if (parsed.IsValidIndex(1))
		{
			if (parsed[1].ToString() == "confirm")
			{
				database->DeleteAllKits();

				AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green,
					"Successfully reset kits");
			}
		}
		else
		{
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Yellow,
				"You are going to reset kits for ALL players\nType 'ResetKits confirm' in console if you want to continue");
		}
	}

	// Rcon

	void ChangeKitAmountRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		const bool succeeded = ChangeKitAmountCbk(rcon_packet->Body, nullptr);
		if (succeeded)
		{
			reply = "Successfully changed kit amount";
		}
		else
		{
			reply = "Couldn't change kit amount";
		}

		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	// Hook

	void Hook_AShooterCharacter_AuthPostSpawnInit(AShooterCharacter* _this)
	{
		AShooterCharacter_AuthPostSpawnInit_original(_this);

		AShooterPlayerController* player = AsaApi::GetApiUtils().FindControllerFromCharacter(static_cast<AShooterCharacter*>(_this));
		if (player == nullptr)
			return;

		// Runs on every spawn: nothing may throw out of the hook
		try
		{
			const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player);
			if (!eos_id.IsEmpty() && !ArkShop::DBHelper::IsPlayerExists(eos_id))
				database->TryAddNewPlayer(eos_id);

			if (AsaApi::Tools::IsPluginLoaded("ArkShopUI"))
				ArkShopUI::EnsureBuff(eos_id);

			const std::string default_kit = ConfigSection(config, "General").value("DefaultKit", "");
			if (!default_kit.empty())
			{
				const FString fdefault_kit(default_kit);

				TArray<FString> kits;
				fdefault_kit.ParseIntoArray(kits, L",", true);

				// Read the player's kits once for all default kits
				const auto player_kit_json = GetPlayerKitsConfig(eos_id);

				for (const auto& kit : kits)
				{
					if (player_kit_json && StoredKitAmount(*player_kit_json, kit.ToString()) > 0
						&& CanUseKit(player, eos_id, kit))
					{
						RedeemKit(player, kit, false, true, 0);
						break;
					}
				}
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected error {}", __FILE__, __FUNCTION__, exception.what());
		}
	}

	void Init()
	{
		auto& commands = AsaApi::GetCommands();

		commands.AddChatCommand(GetText("KitCmd"), Guard::Wrap<&Kit>);
		commands.AddChatCommand(GetText("BuyKitCmd"), Guard::Wrap<&BuyKit>);

		commands.AddConsoleCommand("ChangeKitAmount", Guard::Wrap<&ChangeKitAmountCmd>);
		commands.AddConsoleCommand("ResetKits", Guard::Wrap<&ResetKitsCmd>);

		commands.AddRconCommand("ChangeKitAmount", Guard::Wrap<&ChangeKitAmountRcon>);

		AsaApi::GetHooks().SetHook("AShooterCharacter.AuthPostSpawnInit()", &Hook_AShooterCharacter_AuthPostSpawnInit, &AShooterCharacter_AuthPostSpawnInit_original);
	}

	void Unload()
	{
		auto& commands = AsaApi::GetCommands();

		commands.RemoveChatCommand(GetText("KitCmd"));
		commands.RemoveChatCommand(GetText("BuyKitCmd"));

		commands.RemoveConsoleCommand("ChangeKitAmount");
		commands.RemoveConsoleCommand("ResetKits");

		commands.RemoveRconCommand("ChangeKitAmount");

		AsaApi::GetHooks().DisableHook("AShooterCharacter.AuthPostSpawnInit()", &Hook_AShooterCharacter_AuthPostSpawnInit);
	}
} // namespace Kits // namespace ArkShop