#include "Database/MysqlDB.h"
#include "Database/SqlLiteDB.h"

#include "ArkShop.h"
#include "Guard.h"

#include <fstream>

#include <Permissions.h>
#include <DBHelper.h>
#include <Kits.h>
#include <Points.h>
#include <Store.h>

#include "StoreSell.h"
#include "TimedRewards.h"
#include "ExplorerNotes.h"
#include <ArkShopUIHelper.h>
#include "Helpers.h"

#include "Requests.h"
#include "Ark/AsaApiUtilsMessagingManager.h"

#pragma comment(lib, "AsaApi.lib")
#pragma comment(lib, "Permissions.lib")

DECLARE_HOOK(AShooterGameMode_HandleNewPlayer, bool, AShooterGameMode*, AShooterPlayerController*, UPrimalPlayerData*, AShooterCharacter*, bool);
DECLARE_HOOK(AShooterGameMode_Logout, void, AShooterGameMode*, AController*);
DECLARE_HOOK(URCONServer_Init, bool, URCONServer*, FString, int, UShooterCheatManager*);

FString closed_store_reason;
bool store_enabled = true;
bool plugin_loaded = false;

FString ArkShop::SetMapName()
{
	if (!ArkShop::MapName.IsEmpty())
		return ArkShop::MapName;

	LPWSTR* argv;
	int argc;
	int i;
	FString param(L"-serverkey=");
	FString LocalMapName;

	AsaApi::GetApiUtils().GetShooterGameMode()->GetMapName(&LocalMapName);

	argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (NULL != argv)
	{
		for (i = 0; i < argc; i++)
		{
			FString arg(argv[i]);
			if (arg.Contains(param))
			{
				if (arg.RemoveFromStart(param))
				{
					LocalMapName = arg;
					break;
				}
			}
		}

		LocalFree(argv);
	}

	Log::GetLog()->info("MapName: {}", LocalMapName.ToString());
	ArkShop::MapName = LocalMapName;

	return ArkShop::MapName;
}

void ArkShop::PostToDiscord(const std::wstring log)
{
	if (!ArkShop::discord_enabled || ArkShop::discord_webhook_url.IsEmpty())
		return;

	// Built as JSON rather than by text substitution, so a player name containing " or \ can't
	// produce an invalid payload (Discord rejected it and the post was lost)
	std::string body;
	try
	{
		const nlohmann::json payload = {
			{ "content", "```stylus\n" + AsaApi::Tools::Utf8Encode(log) + "```" },
			{ "username", ArkShop::discord_sender_name },
			{ "avatar_url", nullptr }
		};
		body = payload.dump();
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Couldn't build the Discord message: {}", __FILE__, __FUNCTION__, exception.what());
		return;
	}

	auto ignore_response = [](bool, std::string, std::unordered_map<std::string, std::string>) {};

	API::Requests::Get().CreatePostRequest(
		ArkShop::discord_webhook_url.ToString(),
		ignore_response,
		body,
		"application/json"
	);
}

float ArkShop::getStatValue(float StatModifier, float InitialValueConstant, float RandomizerRangeMultiplier, float StateModifierScale, bool bDisplayAsPercent)
{
	float ItemStatValue;

	if (bDisplayAsPercent)
		InitialValueConstant += 100;

	if (InitialValueConstant > StatModifier)
		StatModifier = InitialValueConstant;

	ItemStatValue = (StatModifier - InitialValueConstant) / (InitialValueConstant * RandomizerRangeMultiplier * StateModifierScale);

	return ItemStatValue;
}

void ArkShop::ApplyItemStats(TArray<UPrimalItem*> items, int armor, int durability, int damage)
{
	if (armor > 0 || durability > 0 || damage > 0)
	{
		for (UPrimalItem* item : items)
		{
			if (item == nullptr)
				continue;

			bool updated = false;

			auto ItemStatInfos = item->ItemStatInfosField();

			if (armor > 0)
			{
				FItemStatInfo itemstat = ItemStatInfos()[EPrimalItemStat::Armor];

				if (itemstat.bUsed)
				{
					float newStat = 0.f;
					bool percent = itemstat.bDisplayAsPercent;

					newStat = getStatValue(static_cast<float>(armor), itemstat.InitialValueConstant, itemstat.RandomizerRangeMultiplier, itemstat.StateModifierScale, percent);

					if (newStat >= 65536.f)
						newStat = 65535;

					item->ItemStatValuesField()()[EPrimalItemStat::Armor] = static_cast<unsigned short>(newStat);
					updated = true;
				}
			}

			if (durability > 0)
			{
				FItemStatInfo itemstat = ItemStatInfos()[EPrimalItemStat::MaxDurability];

				if (itemstat.bUsed)
				{
					float newStat = 0.f;
					bool percent = itemstat.bDisplayAsPercent;

					newStat = getStatValue(static_cast<float>(durability), itemstat.InitialValueConstant, itemstat.RandomizerRangeMultiplier, itemstat.StateModifierScale, percent) + 1;

					if (newStat >= 65536.f)
						newStat = 65535;

					item->ItemStatValuesField()()[EPrimalItemStat::MaxDurability] = static_cast<unsigned short>(newStat);
					item->ItemDurabilityField() = item->GetItemStatModifier(EPrimalItemStat::MaxDurability);
					updated = true;
				}
			}

			if (damage > 0)
			{
				FItemStatInfo itemstat = ItemStatInfos()[EPrimalItemStat::WeaponDamagePercent];

				if (itemstat.bUsed)
				{
					float newStat = 0.f;
					bool percent = itemstat.bDisplayAsPercent;

					newStat = getStatValue(static_cast<float>(damage), itemstat.InitialValueConstant, itemstat.RandomizerRangeMultiplier, itemstat.StateModifierScale, percent);

					if (newStat >= 65536.f)
						newStat = 65535;

					item->ItemStatValuesField()()[EPrimalItemStat::WeaponDamagePercent] = static_cast<unsigned short>(newStat);
					updated = true;
				}
			}

			if (updated)
				item->UpdatedItem(false, false);
		}
	}
}

// Builds custom data for cryopod
FCustomItemData ArkShop::GetDinoCustomItemData(APrimalDinoCharacter* dino, UPrimalItem* saddle)
{
	FCustomItemData customItemData;

	FARKDinoData dinoData;
	dino->GetDinoData(&dinoData);

	//
	// Custom Data Name
	//
	customItemData.CustomDataName = FName("Dino", EFindName::FNAME_Add);

	TArray<FName> names;
	dino->GetColorSetNamesAsArray(&names);
	customItemData.CustomDataNames = names;
	// one time use settings
	customItemData.CustomDataNames.Add(FName("MissionTemporary", EFindName::FNAME_Add));
	customItemData.CustomDataNames.Add(FName("None", EFindName::FNAME_Find));

	//
	// Custom Data Floats
	//
	customItemData.CustomDataFloats = ArkShop::GetCharacterStatsAsFloats(dino);

	//
	// Custom Data Doubles
	//
	auto t1 = AsaApi::GetApiUtils().GetShooterGameMode()->GetWorld()->TimeSecondsField();
	customItemData.CustomDataDoubles.Doubles.Add(t1);
	customItemData.CustomDataDoubles.Doubles.Add(dino->BabyNextCuddleTimeField() - t1);
	customItemData.CustomDataDoubles.Doubles.Add(dino->NextAllowedMatingTimeField());

	const float d1 = static_cast<float>(dino->RandomMutationsMaleField());
	const double d2 = static_cast<double>(d1);
	customItemData.CustomDataDoubles.Doubles.Add(d2);

	const float d3 = static_cast<float>(dino->RandomMutationsFemaleField());
	const double d4 = static_cast<double>(d3);
	customItemData.CustomDataDoubles.Doubles.Add(d4);

	auto stat = dino->MyCharacterStatusComponentField();
	if (stat)
	{
		const double d5 = static_cast<double>(stat->DinoImprintingQualityField());
		customItemData.CustomDataDoubles.Doubles.Add(d5);
	}
	customItemData.CustomDataDoubles.Doubles.Add(static_cast<double>(std::time(nullptr)));

	//
	// Custom Data Strings
	//
	customItemData.CustomDataStrings = ArkShop::GetDinoDataStrings(dino, dinoData.DinoNameInMap, dinoData.DinoName, saddle);

	//
	// Custom Data Classes
	//
	customItemData.CustomDataClasses.Add(dinoData.DinoClass);

	//
	// Custom Data Bytes
	//
	FCustomItemByteArray dinoBytes, saddlebytes;
	dinoBytes.Bytes = dinoData.DinoData;
	customItemData.CustomDataBytes.ByteArrays.Add(dinoBytes);

	if (saddle)
	{
		saddle->GetItemBytes(&saddlebytes.Bytes);
		customItemData.CustomDataBytes.ByteArrays.Add(saddlebytes);
	}
	customItemData.CustomDataBytes.ByteArrays.Add(FCustomItemByteArray());

	FCustomItemByteArray arr = FCustomItemByteArray();
	arr.Bytes.Add(dino->TamedAggressionLevelField());
	customItemData.CustomDataBytes.ByteArrays.Add(arr);

	return customItemData;
}

/**
 * \brief Fits the Tek Stryder's head and chest attachments.
 * \return False if an attachment couldn't be added; the dino has then been destroyed.
 */
bool HandleStryder(APrimalDinoCharacter* dino, int stryderhead, int stryderchest)
{
	UPrimalInventoryComponent* inventory = dino->MyInventoryComponentField();
	if (inventory == nullptr)
		return true;

	// Index 3 (Radar) was unreachable: the guard was < 3
	if (stryderhead >= 0 && stryderhead < 4)
	{
		FString attachmentBP("");
		switch (stryderhead)
		{
		case 0:
			attachmentBP = L"Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderHarvester.PrimalItemArmor_TekStriderHarvester'";
			break;
		case 1:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderSilenceCannon.PrimalItemArmor_TekStriderSilenceCannon'";
			break;
		case 2:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderMachinegun.PrimalItemArmor_TekStriderMachinegun'";
			break;
		case 3:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderRadar.PrimalItemArmor_TekStriderRadar'";
			break;
		}

		UPrimalItem* head = inventory->GetEquippedItemOfType(EPrimalEquipmentType::Hat);
		if (head)
		{
			head->bForceDropDestruction().Set(true);
			head->RemoveItemFromInventory(true, false);

			UClass* attachment_class = UVictoryCore::BPLoadClass(attachmentBP);
			UPrimalItem* item = UPrimalItem::AddNewItem(attachment_class, inventory, true, true, 1, true, 1, false, 0, false, nullptr, 0, false, false, true, false, false, false, AsaApi::GetApiUtils().GetWorld());
			if (item)
			{
				FProperty* setHeadAttachment = dino->FindProperty(FName("set head attachment", EFindName::FNAME_Add));
				if (setHeadAttachment)
					setHeadAttachment->Set(dino, true);

				FProperty* headAttachmentIndex = dino->FindProperty(FName("head attachment index", EFindName::FNAME_Add));
				if (headAttachmentIndex)
					headAttachmentIndex->Set(dino, stryderhead);
			}
			else
			{
				dino->Destroy(false, false);
				return false;
			}
		}
	}

	if (stryderchest >= 0 && stryderchest < 4)
	{
		FString attachmentBP("");
		switch (stryderchest)
		{
		case 0:
			attachmentBP = L"Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderShield.PrimalItemArmor_TekStriderShield'";
			break;
		case 1:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderOnesidedShield.PrimalItemArmor_TekStriderOnesidedShield'";
			break;
		case 2:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderLargeCannon.PrimalItemArmor_TekStriderLargeCannon'";
			break;
		case 3:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderSaddlebags.PrimalItemArmor_TekStriderSaddlebags'";
			break;
		}

		UPrimalItem* chest = inventory->GetEquippedItemOfType(EPrimalEquipmentType::Shirt);
		if (chest)
		{
			chest->bForceDropDestruction().Set(true);
			chest->RemoveItemFromInventory(true, false);

			UClass* attachment_class = UVictoryCore::BPLoadClass(attachmentBP);
			UPrimalItem* item = UPrimalItem::AddNewItem(attachment_class, inventory, true, true, 1, true, 1, false, 0, false, nullptr, 0, false, false, true, false, false, false, AsaApi::GetApiUtils().GetWorld());
			if (item)
			{
				FProperty* setChestAttachment = dino->FindProperty(FName("set chest attachment", EFindName::FNAME_Add));
				if (setChestAttachment)
					setChestAttachment->Set(dino, true);

				FProperty* chestAttachmentIndex = dino->FindProperty(FName("chest attachment index", EFindName::FNAME_Add));
				if (chestAttachmentIndex)
					chestAttachmentIndex->Set(dino, stryderchest);
			}
			else
			{
				dino->Destroy(false, false);
				return false;
			}
		}
	}

	return true;
}

void HandleGacha(APrimalDinoCharacter* dino, nlohmann::json resourceOverrides)
{
	if (resourceOverrides.empty() || resourceOverrides == "")
		return;

	struct Gacha_ResourceStruct
	{
		UClass* Class;
		float BaseQuantity;
	};

	TArray<Gacha_ResourceStruct> overrides;
	for (auto Iter = resourceOverrides.begin(); Iter != resourceOverrides.end(); ++Iter)
	{
		// Runs after the points were taken: skip a bad entry instead of throwing or writing a null class
		FString resource_blueprint(Iter.key());
		UClass* resource_class = UVictoryCore::BPLoadClass(resource_blueprint);
		if (resource_class == nullptr || !Iter.value().is_number())
		{
			Log::GetLog()->error("({} {}) Skipping GachaResources entry {}: blueprint can't be loaded or amount isn't a number",
				__FILE__, __FUNCTION__, Iter.key());
			continue;
		}

		overrides.Emplace(Gacha_ResourceStruct{ resource_class, Iter.value().get<float>() });
	}

	FProperty* resourceProduction = dino->FindProperty(FName("ResourceProduction", EFindName::FNAME_Find));
	if (resourceProduction)
	{
		if (dino->ClassField()->HasProperty(resourceProduction))
		{
			// Byte offset: dino + offset on an APrimalDinoCharacter* would step in units of the class size
			auto* currentList = reinterpret_cast<TArray<Gacha_ResourceStruct>*>(
				reinterpret_cast<char*>(dino) + resourceProduction->Offset_InternalField());
			if (currentList)
			{
				int counter = 0;
				for (auto Iter = currentList->CreateIterator(); Iter; ++Iter)
				{
					if (overrides.IsValidIndex(counter))
					{
						Iter->Class = overrides[counter].Class;
						Iter->BaseQuantity = overrides[counter].BaseQuantity;
					}

					counter += 1;
				}
			}
		}
	}
}

//Spawns dino or gives in cryopod
bool ArkShop::GiveDino(AShooterPlayerController* player_controller, int level, bool neutered, std::string gender, std::string blueprint, std::string saddleblueprint, bool PreventCryo, int stryderhead, int stryderchest, nlohmann::json resourceOverrides)
{
	bool success = false;
	const FString fblueprint(blueprint.c_str());
	APrimalDinoCharacter* dino = AsaApi::GetApiUtils().SpawnDino(player_controller, fblueprint, nullptr, level, true, neutered);
	if (dino)
	{
		if (fblueprint.Contains("Blueprint'/Game/Genesis2/Dinos/TekStrider/TekStrider_Character_BP.TekStrider_Character_BP'"))
		{
			// A failed attachment destroys the dino, so it must not be used after that
			if (!HandleStryder(dino, stryderhead, stryderchest))
				return false;
		}
		else if (fblueprint.Contains("Blueprint'/Game/Extinction/Dinos/Gacha/Gacha_Character_BP.Gacha_Character_BP'"))
			HandleGacha(dino, resourceOverrides);

		if (dino->bUsesGender()())
		{
			if (strcmp(gender.c_str(), "male") == 0)
				dino->bIsFemale() = false;
			else if (strcmp(gender.c_str(), "female") == 0)
				dino->bIsFemale() = true;
		}

		UPrimalItem* saddle = nullptr;
		if (saddleblueprint.size() > 0)
		{
			FString fsaddleblueprint(saddleblueprint.c_str());
			UClass* saddleClass = UVictoryCore::BPLoadClass(fsaddleblueprint);
			if (saddleClass == nullptr)
				Log::GetLog()->error("Saddle blueprint not found, dino given without it: {}", saddleblueprint);
			else
				saddle = UPrimalItem::AddNewItem(saddleClass, dino->MyInventoryComponentField(), true, false, 0, false, 0, false, 0, false, nullptr, 0, false, false, true, false, false, false, AsaApi::GetApiUtils().GetWorld());
		}

		const FString cryo = FString(ArkShop::ConfigSection(ArkShop::config, "General").value("CryoItemPath", "Blueprint'/Game/Extinction/CoreBlueprints/Weapons/PrimalItem_WeaponEmptyCryopod.PrimalItem_WeaponEmptyCryopod'"));
		TSubclassOf<UPrimalItem> cryoClass = UVictoryCore::BPLoadClass(cryo);

		if (!PreventCryo && cryoClass.uClass != nullptr && ArkShop::ConfigSection(ArkShop::config, "General").value("GiveDinosInCryopods", false))
		{
			UPrimalItem* item = UPrimalItem::AddNewItem(cryoClass, nullptr, false, false, 0, false, 0, false, 0, false, nullptr, 0, false, false, true, false, false, false, AsaApi::GetApiUtils().GetWorld());
			if (item)
			{
				if (ArkShop::ConfigSection(ArkShop::config, "General").value("CryoLimitedTime", false))
					item->AddItemDurability((item->ItemDurabilityField() - 3600) * -1, false);

				FCustomItemData customItemData = GetDinoCustomItemData(dino, saddle);
				item->SetCustomItemData(&customItemData);
				item->UpdatedItem(true, false);

				if (player_controller->GetPlayerInventory())
				{
					UPrimalItem* item2 = player_controller->GetPlayerInventory()->AddItemObject(item);

					if (item2)
						success = true;
				}
			}

			dino->Destroy(true, false);
		}
		else
			success = true;
	}

	return success;
}

bool ArkShop::ShouldPreventStoreUse(AShooterPlayerController* player_controller)
{
	bool preventBuying = false;

	if (player_controller && player_controller->GetPlayerCharacter())
	{
		AShooterCharacter* character = player_controller->GetPlayerCharacter();

		//Noglin Buff Cache Controlling Player
		if (ConfigSection(config, "General").value("PreventUseNoglin", true) && !NoglinBuffClass.Get(false))
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlugPostProccess.Buff_BrainSlugPostProccess'";
				TSubclassOf<UObject> archetype;
				UVictoryCore::StringReferenceToClass(&archetype, &buffClassString);
				NoglinBuffClass = GetWeakReference(archetype.uClass);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		////Noglin Buff Cache Controlled Player
		if (ConfigSection(config, "General").value("PreventUseNoglin", true) && !NoglinBuffClass2.Get(false))
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlug_HumanControl.Buff_BrainSlug_HumanControl'";
				TSubclassOf<UObject> archetype;
				UVictoryCore::StringReferenceToClass(&archetype, &buffClassString);
				NoglinBuffClass2 = GetWeakReference(archetype.uClass);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		////Noglin Buff Cache Controlled Dino
		if (ConfigSection(config, "General").value("PreventUseNoglin", true) && !NoglinBuffClass3.Get(false))
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlugControl.Buff_BrainSlugControl'";
				TSubclassOf<UObject> archetype;
				UVictoryCore::StringReferenceToClass(&archetype, &buffClassString);
				NoglinBuffClass3 = GetWeakReference(archetype.uClass);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		if (!preventBuying && ConfigSection(config, "General").value("PreventUseNoglin", true) && (character->HasBuff(NoglinBuffClass.Get(false), true) || character->HasBuff(NoglinBuffClass2.Get(false), true) || character->HasBuff(NoglinBuffClass3.Get(false), true)))
			preventBuying = true;

		if (!preventBuying && ConfigSection(config, "General").value("PreventUseUnconscious", true) && !character->IsConscious())
			preventBuying = true;

		if (!preventBuying && ConfigSection(config, "General").value("PreventUseHandcuffed", true) && character->CurrentWeaponField() && character->CurrentWeaponField()->AssociatedPrimalItemField())
		{
			FString WeaponName;
			character->CurrentWeaponField()->AssociatedPrimalItemField()->GetItemName(&WeaponName, false, true, nullptr);
			if (WeaponName.Contains(L"Handcuffs"))
				preventBuying = true;
		}

		if (!preventBuying && ConfigSection(config, "General").value("PreventUseCarried", true) && character->bIsCarried()())
			preventBuying = true;
	}

	return preventBuying;
}

bool Hook_AShooterGameMode_HandleNewPlayer(AShooterGameMode* _this, AShooterPlayerController* new_player,
	UPrimalPlayerData* player_data, AShooterCharacter* player_character,
	bool is_from_login)
{
	const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(new_player);

	if (!ArkShop::DBHelper::IsPlayerExists(eos_id))
	{
		const bool is_added = ArkShop::database->TryAddNewPlayer(eos_id);
		if (!is_added)
		{
			return AShooterGameMode_HandleNewPlayer_original(_this, new_player, player_data, player_character,
				is_from_login);
		}
	}

	// A missing or mistyped TimedPointsReward setting used to throw here, inside the login hook.
	// The const lookups below also no longer insert empty keys into the live config.
	try
	{
		const auto& timed_reward = ArkShop::ConfigSection(ArkShop::ConfigSection(ArkShop::config, "General"), "TimedPointsReward");
		const bool rewards_enabled = timed_reward.value("Enabled", false);
		const int interval = timed_reward.value("Interval", 0);

		if (rewards_enabled && interval > 0)
		{
			ArkShop::TimedRewards::Get().AddTask(
				FString::Format("Points_{}", eos_id.ToString()), eos_id, [eos_id]()
				{
					const auto& timed_reward_config = ArkShop::ConfigSection(ArkShop::ConfigSection(ArkShop::config, "General"), "TimedPointsReward");
					const auto& groups_map = ArkShop::ConfigSection(timed_reward_config, "Groups");
					const bool stack_rewards = timed_reward_config.value("StackRewards", false);
					auto player_groups = Permissions::GetPlayerGroups(eos_id);

					int high_points_amount = 0;
					for (auto group_iter = groups_map.begin(); group_iter != groups_map.end(); ++group_iter)
					{
						const FString group_name(group_iter.key().c_str());
						if (player_groups.Contains(group_name))
						{
							int points_amount = group_iter.value().value("Amount", 0);

							if (stack_rewards)
								high_points_amount += points_amount;
							else
							{
								if (points_amount > high_points_amount)
									high_points_amount = points_amount;
							}
						}
					}

					if (high_points_amount <= 0 && !timed_reward_config.value("AlwaysSendNotifications", false))
						return;

					ArkShop::Points::AddPoints(high_points_amount, eos_id);
				},
				interval);
		}
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Couldn't start the timed points reward for {}: {}", __FILE__, __FUNCTION__, eos_id.ToString(), exception.what());
	}

	return AShooterGameMode_HandleNewPlayer_original(_this, new_player, player_data, player_character, is_from_login);
}

void Hook_AShooterGameMode_Logout(AShooterGameMode* _this, AController* exiting)
{
	// Remove player from the online list

	const FString& eos_id = AsaApi::IApiUtils::GetEOSIDFromController(exiting);

	ArkShop::TimedRewards::Get().RemovePlayer(eos_id);

	AShooterGameMode_Logout_original(_this, exiting);
}

FString ArkShop::GetText(const std::string& str, const std::string& fallback)
{
	// Look the message up without modifying the config, and without throwing if
	// the Messages section or the entry is missing or not a string
	const auto messages = config.find("Messages");
	if (messages != config.end() && messages->is_object())
	{
		const auto message = messages->find(str);
		if (message != messages->end() && message->is_string())
			return FString(AsaApi::Tools::Utf8Decode(message->get<std::string>()));
	}

	return FString(AsaApi::Tools::Utf8Decode(fallback));
}

const nlohmann::json& ArkShop::ConfigSection(const nlohmann::json& parent, const char* key)
{
	static const nlohmann::json empty = nlohmann::json::object();

	if (!parent.is_object())
		return empty;

	const auto iter = parent.find(key);
	return iter != parent.end() && iter->is_object() ? *iter : empty;
}

int ArkShop::ItemsPerPage()
{
	const auto& general = ConfigSection(config, "General");

	const auto iter = general.find("ItemsPerPage");
	if (iter == general.end() || !iter->is_number_integer() || iter->get<int>() <= 0)
		return 20;

	return iter->get<int>();
}

FString ArkShop::ConfigErrorText()
{
	return GetText("ConfigError", "<RichColor Color=\"1, 0, 0, 1\">This isn't set up correctly. Please tell an admin.</>");
}

ArkShop::ItemSpec ArkShop::ReadItemSpec(const nlohmann::json& item)
{
	ItemSpec spec;
	spec.blueprint = FString(item.value("Blueprint", "").c_str());
	spec.quality = item.value("Quality", 0.f);
	spec.force_blueprint = item.value("ForceBlueprint", false);
	spec.amount = item.value("Amount", 1);
	spec.armor = item.value("Armor", 0);
	spec.durability = item.value("Durability", 0);
	spec.damage = item.value("Damage", 0);
	return spec;
}

// One explorer note: an index (number) or a named note (string, e.g. DEARJANE_EXP_NOTE_1)
void ArkShop::AddExplorerNote(const nlohmann::json& note, ShopCommand& out)
{
	if (note.is_string())
	{
		const std::string name = note.get<std::string>();
		if (name.empty())
			throw std::invalid_argument("an explorer note name is empty");
		out.note_names.push_back(name);
		return;
	}

	const int index = note.get<int>();
	if (index < 0)
		throw std::invalid_argument("an explorer note index is negative");
	out.note_indices.push_back(index);
}

// Every note of a set from the config's ExplorerNoteSets section
void ArkShop::AddExplorerNoteSet(const std::string& set_name, ShopCommand& out)
{
	const auto& sets = ConfigSection(config, "ExplorerNoteSets");
	const auto set = sets.find(set_name);
	if (set == sets.end() || !set->is_array())
		throw std::invalid_argument("ExplorerNoteSets has no set '" + set_name + "'");
	for (const auto& note : *set)
		AddExplorerNote(note, out);
}

bool ArkShop::ResolveItems(AShooterPlayerController* player_controller, const nlohmann::json& entry, const char* key,
	int amount, std::vector<ResolvedItem>& out)
{
	out.clear();

	try
	{
		const nlohmann::json entries = entry.value(key, nlohmann::json::array());
		if (!entries.is_array())
		{
			throw std::runtime_error("the item list isn't an array");
		}

		for (const auto& item : entries)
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
				Log::GetLog()->error("({} {}) Item blueprint not found: {}", __FILE__, __FUNCTION__, spec.blueprint.ToString());
				AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
				return false;
			}

			out.push_back({ std::move(spec), total_amount, archetype.uClass });
		}
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Item list has an invalid entry: {}", __FILE__, __FUNCTION__, exception.what());
		AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
		return false;
	}

	return true;
}

void ArkShop::GiveItems(UPrimalInventoryComponent* inventory, const std::vector<ResolvedItem>& items)
{
	for (const auto& [item, total_amount, itemClass] : items)
	{
		const float quality = item.quality;
		const bool force_blueprint = item.force_blueprint;

		bool stacksInOne = false;
		if (itemClass)
		{
			UPrimalItem* itemCDO = static_cast<UPrimalItem*>(itemClass->GetDefaultObject(true));
			if (itemCDO)
			{
				stacksInOne = itemCDO->GetMaxItemQuantity(AsaApi::GetApiUtils().GetWorld()) <= 1;
			}
		}

		if (stacksInOne || force_blueprint)
		{
			TArray<UPrimalItem*> out_items{};
			for (int i = 0; i < total_amount; ++i)
			{
				TSubclassOf<UPrimalItem> itemClassRef(itemClass);
				UPrimalItem* new_item = UPrimalItem::AddNewItem(
					itemClassRef,
					inventory,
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

			ApplyItemStats(out_items, item.armor, item.durability, item.damage);
		}
		else
		{
			inventory->IncrementItemTemplateQuantity(itemClass, total_amount, true, force_blueprint, nullptr, nullptr, false, false, false, false, true, false, false, false, false, false, nullptr);
		}
	}
}

bool ArkShop::BuildCommands(AShooterPlayerController* player_controller, const FString& eos_id,
	const nlohmann::json& entries, std::vector<ShopCommand>& out)
{
	out.clear();

	try
	{
		const std::string eos_id_str = eos_id.ToString();
		const auto player_id = AsaApi::GetApiUtils().GetPlayerID(player_controller);
		const auto tribe_id = AsaApi::GetApiUtils().GetTribeID(player_controller);

		for (const auto& entry : entries)
		{
			if (entry.is_object() && (entry.find("ExplorerNote") != entry.end() || entry.find("ExplorerNoteSet") != entry.end()))
			{
				ShopCommand note_command;
				note_command.explorer_notes = true;
				if (entry.find("ExplorerNote") != entry.end())
					AddExplorerNote(entry.at("ExplorerNote"), note_command);
				if (entry.find("ExplorerNoteSet") != entry.end())
				{
					const auto& set_names = entry.at("ExplorerNoteSet");
					if (set_names.is_array())
						for (const auto& set_name : set_names)
							AddExplorerNoteSet(set_name.get<std::string>(), note_command);
					else
						AddExplorerNoteSet(set_names.get<std::string>(), note_command);
				}
				out.push_back(std::move(note_command));
				continue;
			}

			const std::string command = entry.value("Command", "");

			ShopCommand shop_command;
			shop_command.command = fmt::format(
				command,
				fmt::arg("eosid", eos_id_str),
				fmt::arg("eos_id", eos_id_str),
				fmt::arg("playerid", player_id),
				fmt::arg("tribeid", tribe_id)
			).c_str();
			shop_command.exec_as_admin = entry.value("ExecuteAsAdmin", false);

			out.push_back(std::move(shop_command));
		}
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("Couldn't prepare the commands for {}: {}", eos_id.ToString(), exception.what());
		out.clear();
		return false;
	}

	return true;
}

void ArkShop::RunCommands(AShooterPlayerController* player_controller, const std::vector<ShopCommand>& commands)
{
	for (const auto& shop_command : commands)
	{
		if (shop_command.explorer_notes)
		{
			// Queued and given a few per second; a single note is shown to the player
			ExplorerNotes::Queue(AsaApi::IApiUtils::GetEOSIDFromController(player_controller),
				shop_command.note_indices, shop_command.note_names, true);
			continue;
		}

		FString fcommand = shop_command.command;

		const bool was_admin = player_controller->bIsAdmin()();

		if (!was_admin && shop_command.exec_as_admin)
			player_controller->bIsAdmin() = true;

		FString command_output;
		player_controller->ConsoleCommand(&command_output, &fcommand, false);

		if (!was_admin && shop_command.exec_as_admin)
			player_controller->bIsAdmin() = false;
	}
}

int ArkShop::GetMaxAmountPerCommand()
{
	constexpr int default_max_amount = 1000;

	const auto general = config.find("General");
	if (general == config.end() || !general->is_object())
		return default_max_amount;

	const auto max_amount = general->find("MaxAmountPerCommand");
	if (max_amount == general->end() || !max_amount->is_number_integer() || max_amount->get<long long>() <= 0)
		return default_max_amount;

	const long long value = max_amount->get<long long>();
	constexpr long long int_max = (std::numeric_limits<int>::max)(); // json.hpp includes <limits>
	return value > int_max ? static_cast<int>(int_max) : static_cast<int>(value);
}

bool ArkShop::IsAmountAllowed(AShooterPlayerController* player_controller, int amount)
{
	const int max_amount = GetMaxAmountPerCommand();
	if (amount <= max_amount)
		return true;

	AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
		*GetText("AmountTooHigh", "<RichColor Color=\"1, 0, 0, 1\">The amount can't be higher than {0}</>"), max_amount);
	return false;
}

bool ArkShop::IsStoreEnabled(AShooterPlayerController* player_controller)
{
	if (!store_enabled)
	{
		AsaApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *closed_store_reason);
		return false;
	}
	return true;
}

void ArkShop::ToogleStore(bool enabled, const FString& reason)
{
	store_enabled = enabled;
	closed_store_reason = reason;
}

void ReadConfig()
{
	const std::string config_path = AsaApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/ArkShop/config.json";
	std::ifstream file{ config_path };
	if (!file.is_open())
	{
		throw std::runtime_error("Can't open config.json");
	}

	// Parse into a separate object so a broken file leaves the current settings untouched
	nlohmann::json new_config;
	file >> new_config;
	file.close();

	if (!new_config.is_object())
	{
		throw std::runtime_error("config.json must contain a JSON object");
	}

	ArkShop::config = std::move(new_config);
	ArkShop::Kits::WarnEmptyKits();
}

void ReloadConfig(APlayerController* player_controller, FString* /*unused*/, bool /*unused*/)
{
	auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

	try
	{
		ReadConfig();

		if (AsaApi::Tools::IsPluginLoaded("ArkShopUI"))
			ArkShopUI::Reload();
	}
	catch (const std::exception& error)
	{
		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Failed to reload config");

		Log::GetLog()->error("Failed to reload config, keeping the current settings: {}", error.what());
		return;
	}

	AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Reloaded config");
}

void ReloadConfigRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
{
	FString reply;

	try
	{
		ReadConfig();

		if (AsaApi::Tools::IsPluginLoaded("ArkShopUI"))
			ArkShopUI::Reload();
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->error("Failed to reload config, keeping the current settings: {}", error.what());

		reply = error.what();
		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
		return;
	}

	reply = "Reloaded config";
	rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
}

void ShowHelp(AShooterPlayerController* player_controller, FString* /*unused*/, int, int)
{
	const FString help = ArkShop::GetText("HelpMessage");
	if (help != AsaApi::Tools::Utf8Decode("No message").c_str())
	{
		const auto& general = ArkShop::ConfigSection(ArkShop::config, "General");
		const float display_time = general.value("ShopDisplayTime", 15.0f);
		const float text_size = general.value("ShopTextSize", 1.3f);
		AsaApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
			*help);
	}
}

void Load()
{
	Log::Get().Init("ArkShop");

	// Nothing in here may throw out of DllMain. A failed DllMain makes LoadLibrary fail and Windows
	// unloads the DLL, and anything already registered with the API (commands, hooks, the messaging
	// manager) would then point into unloaded memory. On any error the plugin stays loaded but inactive.

	try
	{
		ReadConfig();
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->error("{} - ArkShop is inactive. Fix config.json, then reload the plugin or restart the server.", error.what());
		return;
	}

	try
	{
		const auto mysql_conf = ArkShop::config.value("Mysql", nlohmann::json::object());

		if (mysql_conf.value("UseMysql", false))
		{
			ArkShop::database = std::make_unique<MySql>(
				mysql_conf.value("MysqlHost", ""),
				mysql_conf.value("MysqlUser", ""),
				mysql_conf.value("MysqlPass", ""),
				mysql_conf.value("MysqlDB", ""),
				mysql_conf.value("MysqlPlayersTable", "ArkShopPlayers"),
				mysql_conf.value("MysqlPort", 3306),
				mysql_conf.value("MysqlLogTable", "ArkShopLogTransactions"),
				mysql_conf.value("MysqlSSL", true),
				mysql_conf.value("MysqlSSLVerify", false));
		}
		else
		{
			const std::string db_path = ArkShop::config.value("General", nlohmann::json::object()).value("DbPathOverride", "");
			ArkShop::database = std::make_unique<SqlLite>(db_path);
		}
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->error("Failed to open the database: {}", error.what());
		ArkShop::database.reset();
	}

	if (!ArkShop::database || !ArkShop::database->IsReady())
	{
		Log::GetLog()->error("Database is not available - ArkShop is inactive. Check the database settings, then reload the plugin or restart the server.");
		ArkShop::database.reset();
		return;
	}

	try
	{
		// Set before registering anything, so Unload removes whatever was registered if a later step fails
		plugin_loaded = true;

		ArkShop::Points::Init();
		ArkShop::Store::Init();
		ArkShop::Kits::Init();
		ArkShop::StoreSell::Init();
		ArkShop::ExplorerNotes::Init();

		//Discord Functions
		const auto discord_config = ArkShop::config.value("General", nlohmann::json::object()).value("Discord", nlohmann::json::object());

		ArkShop::discord_enabled = discord_config.value("Enabled", false);
		ArkShop::discord_sender_name = discord_config.value("SenderName", "");
		ArkShop::discord_webhook_url = discord_config.value("URL", "").c_str();

		const FString help = ArkShop::GetText("HelpCmd");
		if (help != AsaApi::Tools::Utf8Decode("No message").c_str())
		{
			AsaApi::GetCommands().AddChatCommand(help, ArkShop::Guard::Wrap<&ShowHelp>);
		}

		AsaApi::GetHooks().SetHook("AShooterGameMode.HandleNewPlayer_Implementation(AShooterPlayerController*,UPrimalPlayerData*,AShooterCharacter*,bool)", &Hook_AShooterGameMode_HandleNewPlayer, &AShooterGameMode_HandleNewPlayer_original);
		AsaApi::GetHooks().SetHook("AShooterGameMode.Logout(AController*)", &Hook_AShooterGameMode_Logout, &AShooterGameMode_Logout_original);

		AsaApi::GetCommands().AddConsoleCommand("ArkShop.Reload", ArkShop::Guard::Wrap<&ReloadConfig>);
		AsaApi::GetCommands().AddRconCommand("ArkShop.Reload", ArkShop::Guard::Wrap<&ReloadConfigRcon>);

		// Registered last: only a fully loaded plugin should have a messaging manager
		AsaApi::GetApiUtils().SetMessagingManager<AsaApiUtilsMessagingManager>();
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->error("ArkShop failed to start: {}", error.what());
	}
}

void Unload()
{
	if (!plugin_loaded)
		return;

	plugin_loaded = false;

	const FString help = ArkShop::GetText("HelpCmd");
	if (help != AsaApi::Tools::Utf8Decode("No message").c_str())
	{
		AsaApi::GetCommands().RemoveChatCommand(help);
	}

	AsaApi::GetHooks().DisableHook("AShooterGameMode.HandleNewPlayer_Implementation(AShooterPlayerController*,UPrimalPlayerData*,AShooterCharacter*,bool)", &Hook_AShooterGameMode_HandleNewPlayer);
	AsaApi::GetHooks().DisableHook("AShooterGameMode.Logout(AController*)", &Hook_AShooterGameMode_Logout);

	AsaApi::GetCommands().RemoveConsoleCommand("ArkShop.Reload");
	AsaApi::GetCommands().RemoveRconCommand("ArkShop.Reload");

	ArkShop::Points::Unload();
	ArkShop::Store::Unload();
	ArkShop::Kits::Unload();

	ArkShop::StoreSell::Unload();
	ArkShop::ExplorerNotes::Unload();
}

extern "C" __declspec(dllexport) void Plugin_Unload()
{
	// Stop threads here
	AsaApi::GetCommands().RemoveOnTimerCallback("RewardTimer");
}

BOOL APIENTRY DllMain(HMODULE /*hModule*/, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		Load();
		break;
	case DLL_PROCESS_DETACH:
		Unload();
		break;
	}
	return TRUE;
}