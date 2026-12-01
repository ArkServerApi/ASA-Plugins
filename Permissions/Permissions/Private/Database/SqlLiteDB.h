#pragma once

#include <SQLiteCpp/Database.h>

#include "IDatabase.h"
#include "../Main.h"

class SqlLite : public IDatabase
{
public:
	explicit SqlLite(const std::string& path)
		: db_(path.empty()
				  ? Permissions::GetDbPath()
				  : path, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE)
	{
		try
		{
			db_.exec("PRAGMA journal_mode=WAL;");
			// With WAL, NORMAL skips the flush to disk on every commit (it flushes at checkpoints instead).
			// The database can't be corrupted by a crash or power loss; at worst the last few writes are lost.
			// Group writes run on the game thread, so this keeps a slow disk from stalling the server on each one.
			db_.exec("PRAGMA synchronous=NORMAL;");

			db_.exec("create table if not exists Players ("
				"Id integer primary key autoincrement not null,"
				"EOS_Id text not null COLLATE NOCASE,"
				"Groups text default 'Default,' COLLATE NOCASE,"
				"TimedGroups text default '' COLLATE NOCASE"
				");");
			db_.exec("create table if not exists Tribes ("
				"Id integer primary key autoincrement not null,"
				"TribeId integer default 0,"
				"Groups text default '' COLLATE NOCASE,"
				"TimedGroups text default '' COLLATE NOCASE"
				");");
			db_.exec("create table if not exists Groups ("
				"Id integer primary key autoincrement not null,"
				"GroupName text not null COLLATE NOCASE,"
				"Permissions text default '' COLLATE NOCASE"
				");");

			// Add default groups

			db_.exec("INSERT INTO Groups(GroupName, Permissions)"
				"SELECT 'Admins', '*,'"
				"WHERE NOT EXISTS(SELECT 1 FROM Groups WHERE GroupName = 'Admins');");
			db_.exec("INSERT INTO Groups(GroupName)"
				"SELECT 'Default'"
				"WHERE NOT EXISTS(SELECT 1 FROM Groups WHERE GroupName = 'Default');");

			upgradeDatabase();
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}
	}

	bool IsFieldExists(std::string tableName, std::string fieldName) override
	{
		int count = 0;

		try
		{
			std::string sql = fmt::format("SELECT count(1) FROM pragma_table_info('{}') WHERE name = '{}';", tableName, fieldName);
			SQLite::Statement query(db_, sql);
			query.executeStep();

			count = query.getColumn(0);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({}) Unexpected DB error {}", __FUNCTION__, exception.what());
			return false;
		}

		return count != 0;
	}

	bool IsPlayerExists(const FString& eos_id) override
	{
		bool found = false;

		std::lock_guard<std::mutex> lg(playersMutex);
		if (permissionPlayers.find(eos_id) == permissionPlayers.end())
			found = false;
		else
			found = true;

		return found;
	}

	bool AddPlayer(const FString& eos_id) override
	{
		try
		{
			SQLite::Statement query(db_, "INSERT INTO Players (EOS_Id, Groups) VALUES (?, ?);");
			query.bind(1, eos_id.ToString());
			query.bind(2, "Default,");
			query.exec();

			std::lock_guard<std::mutex> lg(playersMutex);
			permissionPlayers[eos_id] = CachedPermission("Default,", "");

			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return false;
	}

	bool IsGroupExists(const FString& group) override
	{
		bool found = false;

		std::lock_guard<std::mutex> lg(groupsMutex);
		if (permissionGroups.find(group.ToString()) == permissionGroups.end())
			found = false;
		else
			found = true;

		return found;
	}

	TArray<FString> GetPlayerGroups(const FString& eos_id, bool includeTimed = true) override
	{
		TArray<FString> groups;

		if (IsPlayerExists(eos_id))
		{
			std::lock_guard<std::mutex> lg(playersMutex);
			if (includeTimed)
			{
				auto nowSecs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				groups = permissionPlayers[eos_id].getGroups(nowSecs);
			}
			else
			{
				groups = permissionPlayers[eos_id].Groups;
		}
		}

		return groups;
	}

	CachedPermission HydratePlayerGroups(const FString& eos_id) override
	{
		std::lock_guard<std::mutex> lg(playersMutex);
		return permissionPlayers[eos_id];
	}

	TArray<FString> GetGroupPermissions(const FString& group) override
	{
		if (group.IsEmpty())
			return {};

		TArray<FString> permissions;

		if (IsGroupExists(group))
		{
			std::lock_guard<std::mutex> lg(groupsMutex);
			FString permissions_fstr(permissionGroups[group.ToString()].c_str());
			permissions_fstr.ParseIntoArray(permissions, L",", true);
		}

		return permissions;
	}

	TArray<FString> GetAllGroups() override
	{
		TArray<FString> all_groups;

		std::lock_guard<std::mutex> lg(groupsMutex);
		for (auto& group : permissionGroups)
			{
			all_groups.Add(group.first.c_str());
		}

		return all_groups;
	}

	TArray<FString> GetGroupMembers(const FString& group) override
	{
		TArray<FString> members;

		// Copy the ids and release the lock first: IsPlayerInGroup takes playersMutex itself,
		// and std::mutex can't be locked twice by the same thread.
		std::vector<FString> eos_ids;
		{
			std::lock_guard<std::mutex> lg(playersMutex);
			eos_ids.reserve(permissionPlayers.size());
			for (const auto& player : permissionPlayers)
				eos_ids.push_back(player.first);
		}

		for (const FString& eos_id : eos_ids)
		{
			if (Permissions::IsPlayerInGroup(eos_id, group))
				members.Add(eos_id);
		}

		return members;
	}

	std::optional<std::string> AddPlayerToGroup(const FString& eos_id, const FString& group) override
	{
		if (!IsPlayerExists(eos_id))
			AddPlayer(eos_id);

		if (!IsGroupExists(group))
			return  "Group does not exist";

		// Pelayori 29-07-2025: Permissions::IsPlayerInGroup returns also timed permissions so we can't use it to determine if the player is permanently in the group.
		TArray<FString> groups = GetPlayerGroups(eos_id, false);
		if (groups.Contains(group))
			return "Player was already added";

		try
		{
			groups.AddUnique(group);

			FString query_groups("");

			for (const FString& group_name : groups)
				query_groups += group_name + ",";

			SQLite::Statement query(db_, "UPDATE Players SET Groups = ? WHERE EOS_Id = ?;");
			query.bind(1, query_groups.ToString());
			query.bind(2, eos_id.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(playersMutex);
			permissionPlayers[eos_id].Groups.AddUnique(group);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> RemovePlayerFromGroup(const FString& eos_id, const FString& group) override
	{
		if (!IsPlayerExists(eos_id) || !IsGroupExists(group))
			return "Player or group does not exist";

		if (!Permissions::IsPlayerInGroup(eos_id, group))
			return "Player is not in group";

		TArray<FString> groups = GetPlayerGroups(eos_id, false);

		FString new_groups;

		for (const FString& current_group : groups)
		{
			if (current_group != group)
				new_groups += current_group + ",";
		}

		try
		{
			SQLite::Statement query(db_, "UPDATE Players SET Groups = ? WHERE EOS_Id = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, eos_id.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(playersMutex);
			permissionPlayers[eos_id].Groups.Remove(group);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> AddGroup(const FString& group) override
	{
		if (auto invalid = ValidateGroupName(group))
			return invalid;

		if (IsGroupExists(group))
			return "Group already exists";

		try
		{
			SQLite::Statement query(db_, "INSERT INTO Groups (GroupName) VALUES (?);");
			query.bind(1, group.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(groupsMutex);
			permissionGroups[group.ToString()] = "";
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> RemoveGroup(const FString& group) override
	{
		if (!IsGroupExists(group))
			return "Group does not exist";

		// Remove all players from this group
		TArray<FString> group_members = GetGroupMembers(group);
		for (FString player : group_members)
		{
			RemovePlayerFromGroup(player, group);
		}

		// Delete group

		try
		{
			SQLite::Statement query(db_, "DELETE FROM Groups WHERE GroupName = ?;");
			query.bind(1, group.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(groupsMutex);
			permissionGroups.erase(group.ToString());
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> GroupGrantPermission(const FString& group, const FString& permission) override
	{
		if (!IsGroupExists(group))
			return "Group does not exist";

		if (Permissions::IsGroupHasPermission(group, permission))
			return "Group already has this permission";

		try
		{
			SQLite::Statement
				query(db_, "UPDATE Groups SET Permissions = Permissions || ? || ',' WHERE GroupName = ?;");
			query.bind(1, permission.ToString());
			query.bind(2, group.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(groupsMutex);
			std::string groupPermissions = fmt::format("{},{}", permission.ToString(), permissionGroups[group.ToString()]);
			permissionGroups[group.ToString()] = groupPermissions;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> GroupRevokePermission(const FString& group, const FString& permission) override
	{
		if (!IsGroupExists(group))
			return "Group does not exist";

		if (!Permissions::IsGroupHasPermission(group, permission))
			return "Group does not have this permission";

		TArray<FString> permissions = GetGroupPermissions(group);

		FString new_permissions;

		for (const FString& current_perm : permissions)
		{
			if (current_perm != permission)
				new_permissions += current_perm + ",";
		}

		try
		{
			SQLite::Statement query(db_, "UPDATE Groups SET Permissions = ? WHERE GroupName = ?;");
			query.bind(1, new_permissions.ToString());
			query.bind(2, group.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(groupsMutex);
			permissionGroups[group.ToString()] = new_permissions.ToString();
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> AddPlayerToTimedGroup(const FString& eos_id, const FString& group, int secs, int delaySecs) override
	{
		if (!IsPlayerExists(eos_id))
			AddPlayer(eos_id);

		if (!IsGroupExists(group))
			return  "Group does not exist";

		TArray<TimedGroup> groups;
		if (IsPlayerExists(eos_id))
		{
			playersMutex.lock();
			groups = permissionPlayers[eos_id].TimedGroups;
			playersMutex.unlock();
		}

		// Pelayori 29-07-2025: Existing timed permissions timer extension

		// Permissions::IsPlayerInGroup returns also timed permissions so we can't use it to determine if the player is permanently in the group.
		TArray<FString> permanentPlayerGroups = GetPlayerGroups(eos_id, false);
		if (permanentPlayerGroups.Contains(group))
			return "Player is already permanently in this group.";

		long long ExpireAtSecs = 0;
		long long delayUntilSecs = 0;
		if (delaySecs > 0) {
			delayUntilSecs = std::chrono::duration_cast<std::chrono::seconds>((std::chrono::system_clock::now() + std::chrono::seconds(delaySecs)).time_since_epoch()).count();
		}
		ExpireAtSecs = std::chrono::duration_cast<std::chrono::seconds>((std::chrono::system_clock::now() + std::chrono::seconds(secs)).time_since_epoch()).count();

		// If it exists in the timed already, extend the timer, else add it as new
		// TimedGroup has had operator== defined, so we can use Contains
		if (groups.Contains(group))
		{
			TimedGroup* current_group = groups.FindByKey(group);
			if (!current_group)
				groups.Add(TimedGroup{ group, delayUntilSecs, ExpireAtSecs });
			else
			{
				if (current_group->ExpireAtTime < std::time(nullptr))
				{
					current_group->ExpireAtTime = ExpireAtSecs;
					current_group->DelayUntilTime = delayUntilSecs;
				}
				else
					// Still active: extend by the active time only. secs counts from now and includes
					// the delay, which doesn't apply to a group that is already running.
					current_group->ExpireAtTime += (std::max)(secs - delaySecs, 0);
			}
		}
		else
		{
			groups.Add(TimedGroup{ group, delayUntilSecs, ExpireAtSecs });
		}

		FString new_groups;
		for (const TimedGroup& current_group : groups)
		{
			new_groups += FString::Format("{};{};{},", current_group.DelayUntilTime, current_group.ExpireAtTime, current_group.GroupName.ToString());
		}

		try
		{
			SQLite::Statement query(db_, "UPDATE Players SET TimedGroups = ? WHERE EOS_Id = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, eos_id.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(playersMutex);
			permissionPlayers[eos_id].TimedGroups = groups;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> RemovePlayerFromTimedGroup(const FString& eos_id, const FString& group) override
	{
		if (!IsPlayerExists(eos_id) || !IsGroupExists(group))
			return "Player or group does not exist";

		playersMutex.lock();
		TArray<TimedGroup> groups = permissionPlayers[eos_id].TimedGroups;
		playersMutex.unlock();

		FString new_groups;
		int32 groupIndex = INDEX_NONE;
		for (int32 Index = 0; Index != groups.Num(); ++Index)
		{
			const TimedGroup& current_group = groups[Index];
			if (current_group.GroupName != group)
				new_groups += FString::Format("{};{};{},", current_group.DelayUntilTime, current_group.ExpireAtTime, current_group.GroupName.ToString());
			else
				groupIndex = Index;
		}
		if (groupIndex == INDEX_NONE)
			return "Player is not in timed group";

		try
		{
			SQLite::Statement query(db_, "UPDATE Players SET TimedGroups = ? WHERE EOS_Id = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, eos_id.ToString());
			query.exec();

			std::lock_guard<std::mutex> lg(playersMutex);
			permissionPlayers[eos_id].TimedGroups.RemoveAt(groupIndex);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	bool IsTribeExists(int tribeId) override
	{
		bool found = false;

		std::lock_guard<std::mutex> lg(tribesMutex);
		if (permissionTribes.find(tribeId) == permissionTribes.end())
			found = false;
		else
			found = true;

		return found;
	}

	bool AddTribe(int tribeId) override
	{
		try
		{
			SQLite::Statement query(db_, "INSERT INTO Tribes (TribeId) VALUES (?);");
			query.bind(1, static_cast<int64>(tribeId));
			query.exec();

			std::lock_guard<std::mutex> lg(tribesMutex);
			permissionTribes[tribeId] = CachedPermission("", "");

			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return false;
	}

	TArray<FString> GetTribeGroups(int tribeId, bool includeTimed = true) override
	{
		TArray<FString> groups;

		if (IsTribeExists(tribeId))
		{
			std::lock_guard<std::mutex> lg(tribesMutex);
			if (includeTimed)
			{
				auto nowSecs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				groups = permissionTribes[tribeId].getGroups(nowSecs);
			}
			else
			{
				groups = permissionTribes[tribeId].Groups;
			}
		}

		return groups;
	}

	CachedPermission HydrateTribeGroups(int tribeId) override
	{
		std::lock_guard<std::mutex> lg(tribesMutex);
		return permissionTribes[tribeId];
	}

	std::optional<std::string> AddTribeToGroup(int tribeId, const FString& group) override
	{
		if (!IsTribeExists(tribeId))
			AddTribe(tribeId);

		if (!IsGroupExists(group))
			return  "Group does not exist";

		// Pelayori 29-07-2025: Permissions::IsTribeInGroup returns also timed permissions so we can't use it to determine if the tribe is permanently in the group.
		TArray<FString> groups = GetTribeGroups(tribeId, false);
		if (groups.Contains(group))
			return "Tribe was already added";

		try
		{
			groups.AddUnique(group);

			FString query_groups("");

			for (const FString& group_name : groups)
				query_groups += group_name + ",";

			SQLite::Statement query(db_, "UPDATE Tribes SET Groups = ? WHERE TribeId = ?;");
			query.bind(1, query_groups.ToString());
			query.bind(2, static_cast<int64>(tribeId));
			query.exec();

			std::lock_guard<std::mutex> lg(tribesMutex);
			permissionTribes[tribeId].Groups.Add(group);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> RemoveTribeFromGroup(int tribeId, const FString& group) override
	{
		if (!IsTribeExists(tribeId) || !IsGroupExists(group))
			return "Tribe or group does not exist";

		if (!Permissions::IsTribeInGroup(tribeId, group))
			return "Tribe is not in group";

		TArray<FString> groups = GetTribeGroups(tribeId, false);

		FString new_groups;

		for (const FString& current_group : groups)
		{
			if (current_group != group)
				new_groups += current_group + ",";
		}

		try
		{
			SQLite::Statement query(db_, "UPDATE Tribes SET Groups = ? WHERE TribeId = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, static_cast<int64>(tribeId));
			query.exec();

			std::lock_guard<std::mutex> lg(tribesMutex);
			permissionTribes[tribeId].Groups.Remove(group);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> AddTribeToTimedGroup(int tribeId, const FString& group, int secs, int delaySecs) override
	{
		if (!IsTribeExists(tribeId))
			AddTribe(tribeId);

		if (!IsGroupExists(group))
			return  "Group does not exist";

		TArray<TimedGroup> groups;
		if (IsTribeExists(tribeId))
		{
			tribesMutex.lock();
			groups = permissionTribes[tribeId].TimedGroups;
			tribesMutex.unlock();
		}

		// Pelayori 29-07-2025: Existing timed permissions timer extension

		// Permissions::IsTribeInGroup returns also timed permissions so we can't use it to determine if the tribe is permanently in the group.
		TArray<FString> permanentPlayerGroups = GetTribeGroups(tribeId, false);
		if (permanentPlayerGroups.Contains(group))
			return "Player is already permanently in this group.";

		long long ExpireAtSecs = 0;
		long long delayUntilSecs = 0;
		if (delaySecs > 0) {
			delayUntilSecs = std::chrono::duration_cast<std::chrono::seconds>((std::chrono::system_clock::now() + std::chrono::seconds(delaySecs)).time_since_epoch()).count();
		}
		ExpireAtSecs = std::chrono::duration_cast<std::chrono::seconds>((std::chrono::system_clock::now() + std::chrono::seconds(secs)).time_since_epoch()).count();

		// If it exists in the timed already, extend the timer, else add it as new
		// TimedGroup has had operator== defined, so we can use Contains
		if (groups.Contains(group))
		{
			TimedGroup* current_group = groups.FindByKey(group);
			if (!current_group)
				groups.Add(TimedGroup{ group, delayUntilSecs, ExpireAtSecs });
			else
			{
				if (current_group->ExpireAtTime < std::time(nullptr))
				{
					current_group->ExpireAtTime = ExpireAtSecs;
					current_group->DelayUntilTime = delayUntilSecs;
				}
				else
					// Still active: extend by the active time only. secs counts from now and includes
					// the delay, which doesn't apply to a group that is already running.
					current_group->ExpireAtTime += (std::max)(secs - delaySecs, 0);
			}
		}
		else
		{
			groups.Add(TimedGroup{ group, delayUntilSecs, ExpireAtSecs });
		}

		FString new_groups;
		for (const TimedGroup& current_group : groups)
		{
			new_groups += FString::Format("{};{};{},", current_group.DelayUntilTime, current_group.ExpireAtTime, current_group.GroupName.ToString());
		}

		try
		{
			SQLite::Statement query(db_, "UPDATE Tribes SET TimedGroups = ? WHERE TribeId = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, static_cast<int64>(tribeId));
			query.exec();

			std::lock_guard<std::mutex> lg(tribesMutex);
			permissionTribes[tribeId].TimedGroups = groups;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	std::optional<std::string> RemoveTribeFromTimedGroup(int tribeId, const FString& group) override
	{
		if (!IsTribeExists(tribeId) || !IsGroupExists(group))
			return "Tribe or group does not exist";

		tribesMutex.lock();
		TArray<TimedGroup> groups = permissionTribes[tribeId].TimedGroups;
		tribesMutex.unlock();

		FString new_groups;
		int32 groupIndex = INDEX_NONE;
		for (int32 Index = 0; Index != groups.Num(); ++Index)
		{
			const TimedGroup& current_group = groups[Index];
			if (current_group.GroupName != group)
				new_groups += FString::Format("{};{};{},", current_group.DelayUntilTime, current_group.ExpireAtTime, current_group.GroupName.ToString());
			else
				groupIndex = Index;
		}
		if (groupIndex == INDEX_NONE)
			return "Tribe is not in timed group";

		try
		{
			SQLite::Statement query(db_, "UPDATE Tribes SET TimedGroups = ? WHERE TribeId = ?;");
			query.bind(1, new_groups.ToString());
			query.bind(2, static_cast<int64>(tribeId));
			query.exec();

			std::lock_guard<std::mutex> lg(tribesMutex);
			permissionTribes[tribeId].TimedGroups.RemoveAt(groupIndex);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	void Init() override
	{
		// Read everything without holding the cache locks, then swap. A table that failed to read keeps its current cache.
		ApplySync(InitGroups(), InitPlayers(), InitTribes());
	}

	std::optional<std::unordered_map<std::string, std::string>> InitGroups() override
	{
		std::unordered_map<std::string, std::string> pGroups;

		try
		{
			SQLite::Statement query(db_, "SELECT GroupName, Permissions FROM Groups;");
			while (query.executeStep())
			{
				pGroups[query.getColumn(0).getText()] = query.getColumn(1).getText();
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return std::nullopt;
		}

		return pGroups;
	}

	std::optional<std::unordered_map<FString, CachedPermission, FStringHash, FStringEqual>> InitPlayers() override
	{
		std::unordered_map<FString, CachedPermission, FStringHash, FStringEqual> pPlayers;

		try
		{
			SQLite::Statement query(db_, "SELECT EOS_Id, Groups, TimedGroups FROM Players;");
			while (query.executeStep())
			{
				const FString& eos_id = query.getColumn(0).getText();
				FString Groups = query.getColumn(1).getText();
				FString TimedGroups = query.getColumn(2).getText();
				pPlayers[eos_id] = CachedPermission(Groups, TimedGroups);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return std::nullopt;
		}

		return pPlayers;
	}

	std::optional<std::unordered_map<int, CachedPermission>> InitTribes() override
	{
		std::unordered_map<int, CachedPermission> pTribes;

		try
		{
			SQLite::Statement query(db_, "SELECT TribeId, Groups, TimedGroups FROM Tribes;");
			while (query.executeStep())
			{
				int tribeId = query.getColumn(0).getInt();
				FString Groups = query.getColumn(1).getText();
				FString TimedGroups = query.getColumn(2).getText();
				pTribes[tribeId] = CachedPermission(Groups, TimedGroups);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return std::nullopt;
		}

		return pTribes;
	}

	void upgradeDatabase()
	{
		if (!IsFieldExists("players", "TimedGroups"))
		{
			try
			{
				db_.exec("ALTER TABLE players ADD COLUMN TimedGroups text DEFAULT '';");
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->critical("({} {}) Failed to update Permissions players table! {}", __FILE__, __FUNCTION__, exception.what());
			}
		}
	}

private:
	SQLite::Database db_;
};