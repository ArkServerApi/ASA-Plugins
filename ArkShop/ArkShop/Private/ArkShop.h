#pragma once

#include "Database/IDatabase.h"
#include "Base.h"
#include "json.hpp"

namespace ArkShop
{
	inline nlohmann::json config;
	inline std::unique_ptr<IDatabase> database;
	inline TWeakObjectPtr<UClass> NoglinBuffClass;
	inline TWeakObjectPtr<UClass> NoglinBuffClass2;
	inline TWeakObjectPtr<UClass> NoglinBuffClass3;
	inline FString MapName;

	FString SetMapName();
	float getStatValue(float StatModifier, float InitialValueConstant, float RandomizerRangeMultiplier, float StateModifierScale, bool bDisplayAsPercent);
	void ApplyItemStats(TArray<UPrimalItem*> items, int armor, int durability, int damage);
	FCustomItemData GetDinoCustomItemData(APrimalDinoCharacter* dino, UPrimalItem* saddle);
	bool GiveDino(AShooterPlayerController* player_controller, int level, bool neutered, std::string gender, std::string blueprint, std::string saddleblueprint, bool PreventCryo, int stryderhead = -1, int stryderchest = -1, nlohmann::json resourceOverrides = "");
	bool ShouldPreventStoreUse(AShooterPlayerController* player_controller);
	FString GetText(const std::string& str, const std::string& fallback = "No message");

	/**
	 * \brief parent[key] if it is an object, otherwise an empty object. Never copies and never throws.
	 */
	const nlohmann::json& ConfigSection(const nlohmann::json& parent, const char* key);

	/**
	 * \brief General.ItemsPerPage, or 20 if it is missing or not positive
	 */
	int ItemsPerPage();

	/**
	 * \brief Message for a shop item or kit whose config entry can't be used
	 */
	FString ConfigErrorText();

	/**
	 * \brief An item of a shop entry or kit, read from the config before anything is taken from the player
	 */
	struct ItemSpec
	{
		FString blueprint;
		float quality = 0.f;
		bool force_blueprint = false;
		int amount = 1;
		int armor = 0;
		int durability = 0;
		int damage = 0;
	};

	/**
	 * \brief Reads an item entry. Throws if a value has the wrong type.
	 */
	ItemSpec ReadItemSpec(const nlohmann::json& item);

	struct ShopCommand;
	void AddExplorerNote(const nlohmann::json& note, ShopCommand& out);
	void AddExplorerNoteSet(const std::string& set_name, ShopCommand& out);

	/**
	 * \brief An item ready to give: its entry, the quantity for the whole purchase or sale, and its loaded class
	 */
	struct ResolvedItem
	{
		ItemSpec spec;
		int total_amount = 0;
		UClass* item_class = nullptr;
	};

	/**
	 * \brief Reads the item list under key in entry (missing = no items), multiplies each Amount by amount
	 * and loads each class.
	 *
	 * Call before taking anything from the player. Returns false if an entry can't be read, its quantity
	 * doesn't fit, or its blueprint isn't found; the reason is logged and, for an entry or blueprint
	 * problem, the player gets ConfigError.
	 */
	bool ResolveItems(AShooterPlayerController* player_controller, const nlohmann::json& entry, const char* key,
		int amount, std::vector<ResolvedItem>& out);

	/**
	 * \brief Gives resolved items to an inventory, with their Armor, Durability and Damage applied
	 */
	void GiveItems(UPrimalInventoryComponent* inventory, const std::vector<ResolvedItem>& items);

	/**
	 * \brief A console command of a shop entry or kit, already formatted for the player
	 */
	struct ShopCommand
	{
		FString command;
		bool exec_as_admin = false;
		// An entry with "ExplorerNote" or "ExplorerNoteSet" instead of "Command": the notes are unlocked for
		// the player directly (the GiveExplorerNote cheat doesn't run for non-admin players, even with
		// ExecuteAsAdmin), a few per second (see ExplorerNotes.h).
		bool explorer_notes = false;
		std::vector<int> note_indices;
		std::vector<std::string> note_names;   // named notes, e.g. DEARJANE_EXP_NOTE_1
	};

	/**
	 * \brief Formats the "Command" of each entry for this player.
	 *
	 * Call before taking points or a kit: returns false (and logs) if an entry can't be read or a
	 * command can't be formatted, for example because of a stray '{' left from an older config.
	 */
	bool BuildCommands(AShooterPlayerController* player_controller, const FString& eos_id,
		const nlohmann::json& entries, std::vector<ShopCommand>& out);

	/**
	 * \brief Runs commands made by BuildCommands
	 */
	void RunCommands(AShooterPlayerController* player_controller, const std::vector<ShopCommand>& commands);
	int GetMaxAmountPerCommand();
	bool IsAmountAllowed(AShooterPlayerController* player_controller, int amount);
	bool IsStoreEnabled(AShooterPlayerController* player_controller);
	void ToogleStore(bool enabled, const FString& reason = "");

	//Discord Functions
	inline bool discord_enabled;
	inline std::string discord_sender_name;
	inline FString discord_webhook_url;
	void PostToDiscord(const std::wstring log);
} // namespace ArkShop