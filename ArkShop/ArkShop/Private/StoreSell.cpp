#include "StoreSell.h"

#include <Points.h>

#include "ArkShop.h"
#include "Guard.h"
#include "DBHelper.h"
#include "ShopLog.h"
#include <ArkShopUIHelper.h>
#include "Tools.h"

namespace ArkShop::StoreSell
{
	bool SellItem(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		const FString& eos_id,
		int amount)
	{
		bool success = false;

		// Items given in exchange ("Gives", same fields as a shop item's "Items"), resolved before anything
		// is taken. "Give" is accepted too.
		const char* gives_key = item_entry.find("Gives") != item_entry.end() ? "Gives" : "Give";
		std::vector<ResolvedItem> gives;
		if (!ResolveItems(player_controller, item_entry, gives_key, amount, gives))
		{
			return false;
		}

		// Console commands run once per unit sold ("Commands", same fields as a command shop item: Command,
		// ExecuteAsAdmin, placeholders {eosid} {playerid} {tribeid}), formatted before anything is taken
		std::vector<ShopCommand> commands;
		bool commands_ok;
		try
		{
			commands_ok = BuildCommands(player_controller, eos_id, item_entry.value("Commands", nlohmann::json::array()), commands);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Sell entry has invalid Commands: {}", __FILE__, __FUNCTION__, exception.what());
			commands_ok = false;
		}

		if (!commands_ok)
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		// Points paid out. May be 0 when the sale gives items or runs commands instead.
		int price;
		if (!ArkShop::Tools::MultiplyAmount(item_entry.value("Price", 1), amount, price) || price < 0 ||
			(price == 0 && gives.empty() && commands.empty()))
		{
			return false;
		}

		const FString blueprint = FString(item_entry.value("Blueprint", "").c_str());
		int needed_amount;
		if (!ArkShop::Tools::MultiplyAmount(item_entry.value("Amount", 1), amount, needed_amount) || needed_amount <= 0)
		{
			return false;
		}

		AShooterCharacter* character = player_controller->GetPlayerCharacter();
		UPrimalInventoryComponent* inventory = character ? character->MyInventoryComponentField() : nullptr;
		if (inventory == nullptr)
		{
			return false;
		}

		int item_count = 0;

		// Count items

		TArray<UPrimalItem*> items_for_removal;

		TArray<UPrimalItem*> items = inventory->InventoryItemsField();
		for (UPrimalItem* item : items)
		{
			if (item->ClassPrivateField() && item->bAllowRemovalFromInventory()() && !item->bIsEngram()())
			{
				const FString item_bp = AsaApi::GetApiUtils().GetItemBlueprint(item);

				if (item_bp == blueprint)
				{
					items_for_removal.Add(item);

					item_count += item->GetItemQuantity();
					if (item_count >= needed_amount)
					{
						break;
					}
				}
			}
		}

		if (item_count >= needed_amount)
		{
			item_count = 0;

			// Remove items
			for (UPrimalItem* item : items_for_removal)
			{
				item_count += item->GetItemQuantity();

				if (item_count > needed_amount)
				{
					item->SetQuantity(item_count - needed_amount, true);
					inventory->NotifyClientsItemStatus(item, false, false, true, false, false, nullptr, nullptr, false,
						false, true, false);
				}
				else
				{
					inventory->RemoveItem(&item->ItemIDField(), false, false, true, true);
				}
			}

			if (price > 0 && !Points::AddPoints(price, eos_id))
			{
				ShopLog::GetLog()->error("Unexpected error when selling {} for {}", blueprint.ToString(), eos_id.ToString());
				return false;
			}

			GiveItems(inventory, gives);

			for (int i = 0; i < amount && !commands.empty(); ++i)
			{
				RunCommands(player_controller, commands);
			}

			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("SoldItems"));

			success = true;
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("NotEnoughItems"),
				item_count,
				needed_amount);
		}

		return success;
	}

	bool Sell(AShooterPlayerController* player_controller, const FString& item_id, int amount)
	{
		if (AsaApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return false;
		}

		if (amount <= 0)
		{
			amount = 1;
		}

		if (!IsAmountAllowed(player_controller, amount))
		{
			return false;
		}

		bool success = false;

		const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(player_controller);

		if (DBHelper::IsPlayerExists(eos_id))
		{
			const auto& items_list = ConfigSection(config, "SellItems");

			auto item_entry_iter = items_list.find(item_id.ToString());
			if (item_entry_iter == items_list.end() || !item_entry_iter->is_object())
			{
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("WrongId"));
				return false;
			}

			const auto& item_entry = item_entry_iter.value();

			const std::string type = item_entry.value("Type", "");

			if (type == "item")
			{
				success = SellItem(player_controller, item_entry, eos_id, amount);
			}

			if (success)
			{
				const std::wstring log = fmt::format(TEXT("[{}] {}({}) Sold item: '{}' Amount: {}"),
					*ArkShop::SetMapName(),
					*AsaApi::IApiUtils::GetSteamName(player_controller), eos_id.ToString(),
					*item_id,
					amount);

				ShopLog::GetLog()->info(AsaApi::Tools::Utf8Encode(log));
				ArkShop::PostToDiscord(log);
			}
		}

		return success;
	}

	// Chat callbacks

	void ChatSell(AShooterPlayerController* player_controller, FString* message, int, int)
	{
		// Same checks as /buy and /kit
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
				catch (const std::exception& exception)
				{
					Log::GetLog()->warn("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
					return;
				}
			}

			Sell(player_controller, parsed[1], amount);
		}
		else
		{
			AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("SellUsage"));
		}
	}

	void ShowItems(AShooterPlayerController* player_controller, FString* message, int, int senderPlatform)
	{
		const FString& eos_id = AsaApi::GetApiUtils().GetEOSIDFromController(player_controller);

		if (!eos_id.IsEmpty() && AsaApi::Tools::IsPluginLoaded("ArkShopUI") && ArkShopUI::CanUseMod(eos_id))
			return;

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

		if (page < 0)
		{
			return;
		}

		const auto& items_list = ConfigSection(config, "SellItems");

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
				continue;

			const int price = item.value("Price", 0);
			const std::wstring description = AsaApi::Tools::Utf8Decode(item.value("Description", "No description"));

			store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
				AsaApi::Tools::Utf8Decode(iter.key()),
				price);
		}

		AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::White, text_size, display_time, nullptr,
			*store_str);
	}

	// Console callbacks

	void ListInvItemsCmd(APlayerController* controller, FString* /*cmd*/, bool /*unused*/)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(controller);
		AShooterCharacter* character = shooter_controller->GetPlayerCharacter();
		if (!character)
		{
			return;
		}

		UPrimalInventoryComponent* inventory = character->MyInventoryComponentField();
		if (!inventory)
		{
			return;
		}

		TArray<UPrimalItem*> items = inventory->InventoryItemsField();
		for (UPrimalItem* item : items)
		{
			if (item->ClassPrivateField() != nullptr)
			{
				const FString item_bp = AsaApi::GetApiUtils().GetItemBlueprint(item);
				Log::GetLog()->info(item_bp.ToString());
			}
		}
	}

	void Init()
	{
		AsaApi::GetCommands().AddChatCommand(GetText("SellCmd"), Guard::Wrap<&ChatSell>);
		AsaApi::GetCommands().AddChatCommand(GetText("ShopSellCmd"), Guard::Wrap<&ShowItems>);

		AsaApi::GetCommands().AddConsoleCommand(L"ListInvItems", Guard::Wrap<&ListInvItemsCmd>);
	}

	void Unload()
	{
		AsaApi::GetCommands().RemoveChatCommand(GetText("SellCmd"));
		AsaApi::GetCommands().RemoveChatCommand(GetText("ShopSellCmd"));

		AsaApi::GetCommands().RemoveConsoleCommand(L"ListInvItems");
	}
} // namespace StoreSell // namespace ArkShop