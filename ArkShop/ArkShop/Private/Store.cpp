#include <Store.h>

#include <Points.h>
#include <Permissions.h>

#include "ArkShop.h"
#include "Guard.h"
#include "DBHelper.h"
#include "ShopLog.h"
#include "ArkShopUIHelper.h"
#include "Kits.h"
#include "Tools.h"

namespace ArkShop::Store
{
	/**
	 * \brief Buy an item from shop
	 */
	bool BuyItem(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry, const FString& eos_id,
		int amount)
	{
		bool success = false;

		if (amount <= 0)
		{
			amount = 1;
		}

		const int price = item_entry.value("Price", 0);
		int final_price;
		if (!ArkShop::Tools::MultiplyAmount(price, amount, final_price) || final_price <= 0)
		{
			return false;
		}

		const int points = Points::GetPoints(eos_id);

		UPrimalInventoryComponent* playerInventory = player_controller->GetPlayerInventory();
		if (playerInventory == nullptr)
		{
			return false;
		}

		// Read every item, resolve its class and check its total quantity before taking any points
		struct ResolvedItem
		{
			ItemSpec spec;
			int total_amount;
			UClass* item_class;
		};

		std::vector<ResolvedItem> items;
		try
		{
			for (const auto& item : item_entry.value("Items", nlohmann::json::array()))
			{
				ItemSpec spec = ReadItemSpec(item);

				int total_amount;
				if (!ArkShop::Tools::MultiplyAmount(spec.amount, amount, total_amount))
				{
					return false;
				}

				FString fblueprint = spec.blueprint;
				TSubclassOf<UObject> archetype;
				UVictoryCore::StringReferenceToClass(&archetype, &fblueprint);
				if (archetype.uClass == nullptr)
				{
					Log::GetLog()->error("({} {}) Shop item blueprint not found: {}", __FILE__, __FUNCTION__, spec.blueprint.ToString());
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
					return false;
				}

				items.push_back({ std::move(spec), total_amount, archetype.uClass });
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Shop item has an invalid entry: {}", __FILE__, __FUNCTION__, exception.what());
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		if (points >= final_price && Points::SpendPoints(final_price, eos_id))
		{
			for (const auto& [item, total_amount, itemClass] : items)
			{
				const float quality = item.quality;
				const bool force_blueprint = item.force_blueprint;
				const int armor = item.armor;
				const int durability = item.durability;
				const int damage = item.damage;

				bool stacksInOne = false;
				if (itemClass)
				{
					UPrimalItem* itemCDO = static_cast<UPrimalItem*>(itemClass->GetDefaultObject(true));
					if (itemCDO)
					{
						stacksInOne = itemCDO->GetMaxItemQuantity(AsaApi::GetApiUtils().GetWorld()) <= 1;
					}
				}

				{
					if (stacksInOne || force_blueprint)
					{
						TArray<UPrimalItem*> out_items{};
						for (int i = 0; i < total_amount; ++i)
						{
							TSubclassOf<UPrimalItem> itemClassRef(itemClass);
							UPrimalItem* new_item = UPrimalItem::AddNewItem(
									itemClassRef,
									playerInventory,
									false,
									false,
									quality,
									!force_blueprint,
									1,
									force_blueprint,
									0,
									false,
									nullptr,
									0,
									false,
									false,
									true,
									false,
									false,
									false,
									AsaApi::GetApiUtils().GetWorld()
								);

							if (new_item != nullptr)
								out_items.Add(new_item);
						}

						ApplyItemStats(out_items, armor, durability, damage);
					}
					else
					{
						playerInventory->IncrementItemTemplateQuantity(itemClass, total_amount, true, force_blueprint, nullptr, nullptr, false, false, false, false, true, false, false, false, false, false, nullptr);
					}
				}
			}

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtItem"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy an unlockengram from shop
	*/
	bool UnlockEngram(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		const FString& eos_id)
	{
		bool success = false;
		const int price = item_entry.value("Price", 0);

		// Read the engrams before taking any points
		std::vector<FString> blueprints;
		for (const auto& item : item_entry.value("Items", nlohmann::json::array()))
		{
			blueprints.emplace_back(item.value("Blueprint", ""));
		}

		auto* cheat_manager = static_cast<UShooterCheatManager*>(player_controller->CheatManagerField().Get());
		if (cheat_manager == nullptr)
		{
			Log::GetLog()->error("({} {}) No cheat manager for {}", __FILE__, __FUNCTION__, eos_id.ToString());
			return false;
		}

		const int points = Points::GetPoints(eos_id);

		if (points >= price && Points::SpendPoints(price, eos_id))
		{
			for (auto& fblueprint : blueprints)
			{
				cheat_manager->UnlockEngram(&fblueprint);
			}

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtItem"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy an Command from shop
	*/
	bool BuyCommand(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry, FString eos_id)
	{
		bool success = false;
		const int price = item_entry.value("Price", 0);

		// Format the commands before taking any points: a bad command string used to throw after the points were spent
		std::vector<ShopCommand> commands;
		if (!BuildCommands(player_controller, eos_id, item_entry.value("Items", nlohmann::json::array()), commands))
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		const int points = Points::GetPoints(eos_id);

		if (points >= price && Points::SpendPoints(price, eos_id))
		{
			RunCommands(player_controller, commands);

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtItem"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy a dino from shop
	*/
	bool BuyDino(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry, const FString& eos_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		const int level = item_entry.value("Level", 1);
		const bool neutered = item_entry.value("Neutered", false);
		std::string gender = item_entry.value("Gender", "random");
		std::string saddleblueprint = item_entry.value("SaddleBlueprint", "");
		std::string blueprint = item_entry.value("Blueprint", "");
		bool preventCryo = item_entry.value("PreventCryo", false);
		const int stryderhead = item_entry.value("StryderHead", -1);
		const int stryderchest = item_entry.value("StryderChest", -1);
		nlohmann::json resourceoverrides = item_entry.value("GachaResources", nlohmann::json());

		const int points = Points::GetPoints(eos_id);

		if (points >= price && Points::SpendPoints(price, eos_id))
		{
			success = ArkShop::GiveDino(player_controller, level, neutered, gender, blueprint, saddleblueprint, preventCryo, stryderhead, stryderchest, resourceoverrides);
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("NoPoints"));
			return success;
		}

		if (success)
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("BoughtDino"));
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("RefundError"));
			Points::RefundPoints(price, eos_id); //refund
		}

		return success;
	}

	/**
	* \brief Buy a beacon from shop
	*/
	bool BuyBeacon(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		const FString& eos_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		std::string class_name = item_entry.value("ClassName", "");

		auto* cheatManager = static_cast<UShooterCheatManager*>(player_controller->CheatManagerField().Get());
		if (cheatManager == nullptr)
		{
			Log::GetLog()->error("({} {}) No cheat manager for {}", __FILE__, __FUNCTION__, eos_id.ToString());
			return false;
		}

		const int points = Points::GetPoints(eos_id);

		if (points >= price && Points::SpendPoints(price, eos_id))
		{
			FString fclass_name(class_name.c_str());

			cheatManager->Summon(&fclass_name);

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtBeacon"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy experience from shop
	*/
	bool BuyExperience(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		const FString& eos_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		const float amount = item_entry.value("Amount", 1.f);
		const bool give_to_dino = item_entry.value("GiveToDino", false);

		if (!give_to_dino && AsaApi::IApiUtils::IsRidingDino(player_controller))
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("RidingDino"));
			return false;
		}

		const int points = Points::GetPoints(eos_id);

		if (points >= price && Points::SpendPoints(price, eos_id))
		{
			player_controller->AddExperience(amount, false, true, EXPType::XP_GENERIC);

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtExp"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	bool BuyUnguarded(AShooterPlayerController* player_controller, const FString& item_id, int amount)
	{
		if (AsaApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return false;
		}

		if (amount <= 0)
		{
			amount = 1;
		}

		bool success = false;

		const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player_controller);

		if (DBHelper::IsPlayerExists(eos_id))
		{
			const auto& items_list = ConfigSection(config, "ShopItems");

			auto item_entry_iter = items_list.find(item_id.ToString());
			if (item_entry_iter == items_list.end() || !item_entry_iter->is_object())
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("WrongId"));
				return false;
			}

			const auto& item_entry = item_entry_iter.value();

			const std::string type = item_entry.value("Type", "");

			// Check if player has permisson to buy this

			const std::string permissions = item_entry.value("Permissions", "");
			if (!permissions.empty())
			{
				const FString fpermissions(permissions);

				TArray<FString> groups;
				fpermissions.ParseIntoArray(groups, L",", true);

				bool has_permissions = false;

				for (const auto& group : groups)
				{
					if (Permissions::IsPlayerInGroup(eos_id, group))
					{
						has_permissions = true;
						break;
					}
				}

				if (!has_permissions)
				{
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("NoPermissionsStore"), type);
					return false;
				}
			}

			const int min_level = item_entry.value("MinLevel", 1);
			const int max_level = item_entry.value("MaxLevel", 999);

			auto* primal_character = static_cast<APrimalCharacter*>(player_controller->GetPlayerCharacter());
			UPrimalCharacterStatusComponent* char_component = primal_character ? primal_character->MyCharacterStatusComponentField() : nullptr;
			if (char_component == nullptr)
			{
				return false;
			}

			const int level = char_component->BaseCharacterLevelField() + char_component->ExtraCharacterLevelField();
			if (level < min_level || level > max_level)
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("BadLevel"), min_level, max_level);
				return false;
			}

			// The amount only applies to items; other types always give one
			if (type == "item" && !IsAmountAllowed(player_controller, amount))
			{
				return false;
			}

			const int price = item_entry.value("Price", 0);
			int final_price = price;
			if (type == "item")
			{
				success = BuyItem(player_controller, item_entry, eos_id, amount);
				if (success)
					final_price = price * amount; // BuyItem succeeded, so this was range-checked there
			}
			else if (type == "dino")
			{
				success = BuyDino(player_controller, item_entry, eos_id);
			}
			else if (type == "beacon")
			{
				success = BuyBeacon(player_controller, item_entry, eos_id);
			}
			else if (type == "experience")
			{
				success = BuyExperience(player_controller, item_entry, eos_id);
			}
			else if (type == "unlockengram")
			{
				success = UnlockEngram(player_controller, item_entry, eos_id);
			}
			else if (type == "command")
			{
				success = BuyCommand(player_controller, item_entry, eos_id);
			}

			if (success)
			{
				const std::wstring log = fmt::format(TEXT("[{}] {}({}) Bought item: '{}' Amount: {} Total Spent Points: {}"),
					*ArkShop::SetMapName(),
					*AsaApi::IApiUtils::GetSteamName(player_controller),
					eos_id.ToString(),
					*item_id, amount,
					final_price);

				ShopLog::GetLog()->info(AsaApi::Tools::Utf8Encode(log));
				ArkShop::PostToDiscord(log);
			}
		}

		return success;
	}

	bool Buy(AShooterPlayerController* player_controller, const FString& item_id, int amount)
	{
		// Exported (ArkShopUI calls it), so nothing may throw into the caller
		try
		{
			return BuyUnguarded(player_controller, item_id, amount);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected error buying '{}': {}", __FILE__, __FUNCTION__, item_id.ToString(), exception.what());
			// Tell the player instead of leaving the purchase silent; nothing was spent before the throw.
			try
			{
				if (player_controller)
					AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			}
			catch (...)
			{
			}
			return false;
		}
	}

	// Chat callbacks

	void ChatBuy(AShooterPlayerController* player_controller, FString* message, int, int senderPlatform)
	{
		if (!IsStoreEnabled(player_controller))
			return;

		if (ShouldPreventStoreUse(player_controller))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			int amount = 0;

			if (parsed.IsValidIndex(2))
			{
				try
				{
					amount = std::stoi(*parsed[2]);
				}
				catch (const std::exception&)
				{
					return;
				}
			}

			Buy(player_controller, parsed[1], amount);
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BuyUsage"));
		}
	}

	void ShowItems(AShooterPlayerController* player_controller, FString* message, int, int senderPlatform)
	{
		const FString& eos_id = AsaApi::GetApiUtils().GetEOSIDFromController(player_controller);

		if (!eos_id.IsEmpty() && AsaApi::Tools::IsPluginLoaded("ArkShopUI") && ArkShopUI::CanUseMod(eos_id))
		{
			if (ArkShopUI::RequestUI(eos_id))
			{
				int points = Points::GetPoints(eos_id);
				ArkShopUI::UpdatePoints(eos_id, points);

				ArkShop::Kits::InitKitData(eos_id);
				return;
			}
		}

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		int page = 0;

		if (parsed.IsValidIndex(1))
		{
			try
			{
				page = std::stoi(*parsed[1]) - 1;
			}
			catch (const std::exception&)
			{
				return;
			}
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("ShopUsage"));
		}

		if (page < 0)
		{
			return;
		}

		const auto& items_list = ConfigSection(config, "ShopItems");

		const auto& general = ConfigSection(config, "General");
		const int items_per_page = ItemsPerPage();
		const float display_time = general.value("ShopDisplayTime", 15.0f);
		const float text_size = general.value("ShopTextSize", 1.3f);

		const unsigned start_index = page * items_per_page;
		if (start_index >= items_list.size())
		{
			return;
		}

		auto start = items_list.begin();
		advance(start, start_index);

		FString store_str = "";

		for (auto iter = start; iter != items_list.end(); ++iter)
		{
			const size_t i = distance(items_list.begin(), iter);
			if (i == start_index + items_per_page)
			{
				break;
			}

			const auto& item = iter.value();
			if (!item.is_object())
			{
				continue;
			}

			const int price = item.value("Price", 0);
			const std::string type = item.value("Type", "");
			const std::wstring description = AsaApi::Tools::Utf8Decode(item.value("Description", "No description"));

			if (type == "dino")
			{
				const int level = item.value("Level", 1);

				store_str += FString::Format(*GetText("StoreListDino"), i + 1, description, level,
					AsaApi::Tools::Utf8Decode(iter.key()), price);
			}
			else
			{
				store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
					AsaApi::Tools::Utf8Decode(iter.key()),
					price);
			}
		}

		store_str = FString::Format(*GetText("StoreListFormat"), *store_str);

		AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
			*store_str);

		FString shopmessage = GetText("ShopMessage");
		if (shopmessage != AsaApi::Tools::Utf8Decode("No message").c_str())
		{
			shopmessage = FString::Format(*shopmessage, page + 1,
				items_list.size() % items_per_page == 0
				? items_list.size() / items_per_page
				: items_list.size() / items_per_page + 1);
			AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time,
				nullptr,
				*shopmessage);
		}
	}

	bool findCaseInsensitive(const std::wstring& data, const std::wstring& toSearch, size_t pos = 0)
	{
		std::wstring dataLower = data;
		std::wstring toSearchLower = toSearch;

		std::transform(dataLower.begin(), dataLower.end(), dataLower.begin(), ::towlower);
		std::transform(toSearchLower.begin(), toSearchLower.end(), toSearchLower.begin(), ::towlower);

		return dataLower.find(toSearchLower, pos) != std::wstring::npos;
	}

	void FindItems(AShooterPlayerController* player_controller, FString* message, int, int)
	{
		std::wstring searchTerm;
		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			searchTerm = AsaApi::Tools::Utf8Decode(parsed[1].ToString());
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("ShopFindUsage"));
			return;
		}

		const auto& items_list = ConfigSection(config, "ShopItems");

		const auto& general = ConfigSection(config, "General");
		const int items_per_page = ItemsPerPage();
		const float display_time = general.value("ShopDisplayTime", 15.0f);
		const float text_size = general.value("ShopTextSize", 1.3f);

		FString store_str = "";

		int count = 0;
		for (auto iter = items_list.begin(); iter != items_list.end(); ++iter)
		{
			bool found = false;

			const size_t i = distance(items_list.begin(), iter);

			const auto& item = iter.value();
			if (!item.is_object())
				continue;

			std::wstring key = AsaApi::Tools::Utf8Decode(iter.key());
			if (findCaseInsensitive(key, searchTerm))
				found = true;

			const int price = item.value("Price", 0);
			const std::string type = item.value("Type", "");
			const std::wstring description = AsaApi::Tools::Utf8Decode(item.value("Description", "No description"));

			if (!found && findCaseInsensitive(description, searchTerm))
				found = true;

			if (found)
			{
				if (count >= items_per_page)
				{
					store_str += FString::Format(*GetText("ShopFindTooManyResults"));
					break;
				}
				if (type == "dino")
				{
					const int level = item.value("Level", 1);

					store_str += FString::Format(*GetText("StoreListDino"), i + 1, description, level,
						AsaApi::Tools::Utf8Decode(iter.key()), price);
				}
				else
				{
					store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
						AsaApi::Tools::Utf8Decode(iter.key()),
						price);
				}

				count++;
			}
		}

		if (store_str.IsEmpty())
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("ShopFindNotFound"));
		}
		else
		{
			store_str = FString::Format(*GetText("StoreListFormat"), *store_str);

			AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
				*store_str);
		}
	}

	bool IsStoreEnabled(AShooterPlayerController* player_controller)
	{
		return ArkShop::IsStoreEnabled(player_controller);
	}

	void ToogleStore(bool enabled, const FString& reason)
	{
		ArkShop::ToogleStore(enabled, reason);
	}

	void Init()
	{
		auto& commands = AsaApi::GetCommands();

		commands.AddChatCommand(GetText("BuyCmd"), Guard::Wrap<&ChatBuy>);
		commands.AddChatCommand(GetText("ShopCmd"), Guard::Wrap<&ShowItems>);
		commands.AddChatCommand(GetText("ShopFindCmd"), Guard::Wrap<&FindItems>);
	}

	void Unload()
	{
		auto& commands = AsaApi::GetCommands();

		commands.RemoveChatCommand(GetText("BuyCmd"));
		commands.RemoveChatCommand(GetText("ShopCmd"));
		commands.RemoveChatCommand(GetText("ShopFindCmd"));
	}
} // namespace Store // namespace ArkShop