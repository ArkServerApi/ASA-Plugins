#pragma once

#include <API/Ark/Ark.h>

#include <optional>

enum class TransferResult
{
	Success,
	InsufficientPoints,
	Failed
};

class IDatabase
{
public:
	virtual ~IDatabase() = default;

	/**
	 * \brief False if the backend could not be opened at startup
	 */
	virtual bool IsReady() const { return true; }

	virtual bool TryAddNewPlayer(const FString& eos_id) = 0;
	virtual bool IsPlayerExists(const FString& eos_id) = 0;

	// Kits

	/**
	 * \brief The player's kits JSON: "{}" when the player has no row or an empty value,
	 * nullopt when the read failed. Callers must not save kit data they could not read.
	 */
	virtual std::optional<std::string> GetPlayerKits(const FString& eos_id) = 0;
	virtual bool UpdatePlayerKits(const FString& eos_id, const std::string& kits_data) = 0;
	virtual bool DeleteAllKits() = 0;

	// Points

	virtual int GetPoints(const FString& eos_id) = 0;
	virtual bool SetPoints(const FString& eos_id, int amount) = 0;
	virtual bool AddPoints(const FString& eos_id, int amount) = 0;
	virtual bool SpendPoints(const FString& eos_id, int amount) = 0;
	virtual TransferResult TransferPoints(const FString& sender, const FString& recipient, int amount) = 0;
	virtual bool AddTotalSpent(const FString& eos_id, int amount) = 0;
	virtual int GetTotalSpent(const FString& eos_id) = 0;
	virtual bool DeleteAllPoints() = 0;
};
