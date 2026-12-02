#pragma once

#include <mysql++11.h>

#include "IDatabase.h"

class MySql : public IDatabase
{
public:
	explicit MySql(std::string server, std::string username, std::string password, std::string db_name, const unsigned int port,
		std::string table_players, std::string table_groups, std::string table_tribes)
		: table_players_(move(table_players)), table_tribes_(move(table_tribes)),
		  table_groups_(move(table_groups))
	{
		try
		{
			daotk::mysql::connect_options options;
			options.server = move(server);
			options.username = move(username);
			options.password = move(password);
			options.dbname = move(db_name);
			options.autoreconnect = true;
			options.timeout = 30;
			options.port = port;
			options.ssl_enforce = true;
			options.ssl_verify_server_cert = false;
			options_ = options;

			bool result = db_.open(options);
			if (!result)
			{
				Log::GetLog()->critical("Failed to open connection!");
				return;
			}

			result = db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
			                               "Id INT NOT NULL AUTO_INCREMENT,"
			                               "EOS_Id VARCHAR(50) NOT NULL,"
			                               "PermissionGroups VARCHAR(256) NOT NULL DEFAULT 'Default,',"
				"TimedPermissionGroups VARCHAR(256) NOT NULL DEFAULT '',"
			                               "PRIMARY KEY(Id),"
			                               "UNIQUE INDEX EOS_Id_UNIQUE (EOS_Id ASC));", table_players_));
			result = db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
				"Id INT NOT NULL AUTO_INCREMENT,"
				"TribeId BIGINT(11) NOT NULL,"
				"PermissionGroups VARCHAR(256) NOT NULL DEFAULT '',"
				"TimedPermissionGroups VARCHAR(256) NOT NULL DEFAULT '',"
				"PRIMARY KEY(Id),"
				"UNIQUE INDEX TribeId_UNIQUE (TribeId ASC));", table_tribes_));
			result |= db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
			                                "Id INT NOT NULL AUTO_INCREMENT,"
			                                "GroupName VARCHAR(128) NOT NULL,"
			                                "Permissions VARCHAR(768) NOT NULL DEFAULT '',"
			                                "PRIMARY KEY(Id),"
			                                "UNIQUE INDEX GroupName_UNIQUE (GroupName ASC));", table_groups_));

			// Add default groups
			result |= db_.query(fmt::format("INSERT INTO {} (GroupName, Permissions)"
			                                "SELECT 'Admins', '*,'"
			                                "WHERE NOT EXISTS(SELECT 1 FROM {} WHERE GroupName = 'Admins');",
			                                table_groups_,
			                                table_groups_));
			result |= db_.query(fmt::format("INSERT INTO {} (GroupName)"
			                                "SELECT 'Default'"
			                                "WHERE NOT EXISTS(SELECT 1 FROM {} WHERE GroupName = 'Default');",
			                                table_groups_,
			                                table_groups_));

			upgradeDatabase(db_name);

			if (!result)
			{
				Log::GetLog()->critical("({} {}) Failed to create table!", __FILE__, __FUNCTION__);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->critical("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}
	}

	bool IsFieldExists(std::string tableName, std::string fieldName) override
	{
		try
		{
			auto result = db_.query(fmt::format(
				"SHOW COLUMNS FROM {} LIKE '{}';",
				tableName, fieldName)).count();
			return result > 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({}) Unexpected DB error {}", __FUNCTION__, exception.what());
			return false;
		}
	}
	
	bool IsPlayerExists(const FString& eos_id) override
	{
		std::lock_guard<std::mutex> lg(playersMutex);
		if (permissionPlayers.find(eos_id) == permissionPlayers.end())
			return false;

		return true;
	}
	
	bool AddPlayer(const FString& eos_id) override
	{
		const LocalWrite write(*this);
		try
		{
			if (db_.query(fmt::format("INSERT INTO {} (EOS_Id, PermissionGroups) VALUES ('{}', '{}');", table_players_, Esc(eos_id.ToString()), "Default,")))
			{
				std::lock_guard<std::mutex> lg(playersMutex);
				permissionPlayers[eos_id] = CachedPermission("Default,", "");
				return true;
			}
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
		std::lock_guard<std::mutex> lg(groupsMutex);
		if (permissionGroups.find(group.ToString()) == permissionGroups.end())
			return false;

		return true;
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
		std::unordered_map<std::string, std::string> localGroups;

		groupsMutex.lock();
		localGroups = permissionGroups;
		groupsMutex.unlock();

		for (auto& group : localGroups)
			   {
			all_groups.Add(group.first.c_str());
		}

		return all_groups;
	}

	TArray<FString> GetGroupMembers(const FString& group) override
	{
		TArray<FString> members;
		std::unordered_map<FString, CachedPermission, FStringHash, FStringEqual> localPlayers;

		playersMutex.lock();
		localPlayers = permissionPlayers;
		playersMutex.unlock();

		for (auto& players : localPlayers)
		{
			if (Permissions::IsPlayerInGroup(players.first, group))
				members.Add(players.first);
		}

		return members;
	}

	std::optional<std::string> AddPlayerToGroup(const FString& eos_id, const FString& group) override
	{
		const LocalWrite write(*this);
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

			for (const FString& f : groups)
				query_groups += f + ",";

			const bool res = db_.query(fmt::format("UPDATE {} SET PermissionGroups = '{}' WHERE EOS_Id = '{}';", table_players_, Esc(query_groups.ToString()), Esc(eos_id.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(playersMutex);
				permissionPlayers[eos_id].Groups.AddUnique(group);
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("UPDATE {} SET PermissionGroups = '{}' WHERE EOS_Id = '{}';", table_players_, Esc(new_groups.ToString()), Esc(eos_id.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(playersMutex);
				permissionPlayers[eos_id].Groups.Remove(group);
			}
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
		const LocalWrite write(*this);
		if (auto invalid = ValidateGroupName(group))
			return invalid;

		if (IsGroupExists(group))
			return "Group already exists";

		try
		{
			const bool res = db_.query(fmt::format("INSERT INTO {} (GroupName) VALUES ('{}');", table_groups_, Esc(group.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(groupsMutex);
				permissionGroups[group.ToString()] = "";
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("DELETE FROM {} WHERE GroupName = '{}';", table_groups_, Esc(group.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(groupsMutex);
				permissionGroups.erase(group.ToString());
			}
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
		const LocalWrite write(*this);
		if (!IsGroupExists(group))
			return "Group does not exist";

		if (Permissions::IsGroupHasPermission(group, permission))
			return "Group already has this permission";

		try
		{
			const bool res = db_.query(fmt::format("UPDATE {} SET Permissions = concat(Permissions, '{},') WHERE GroupName = '{}';", table_groups_, Esc(permission.ToString()), Esc(group.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(groupsMutex);
				std::string groupPermissions = fmt::format("{},{}", permission.ToString(), permissionGroups[group.ToString()]);
				permissionGroups[group.ToString()] = groupPermissions;
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("UPDATE {} SET Permissions = '{}' WHERE GroupName = '{}';", table_groups_, Esc(new_permissions.ToString()), Esc(group.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(groupsMutex);
				permissionGroups[group.ToString()] = new_permissions.ToString();
			}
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
		const LocalWrite write(*this);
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
					current_group->ExpireAtTime += secs;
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
			const bool res = db_.query(fmt::format("UPDATE {} SET TimedPermissionGroups = '{}' WHERE EOS_Id = '{}';", table_players_, Esc(new_groups.ToString()), Esc(eos_id.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(playersMutex);
				permissionPlayers[eos_id].TimedGroups = groups;
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("UPDATE {} SET TimedPermissionGroups = '{}' WHERE EOS_Id = '{}';", table_players_, Esc(new_groups.ToString()), Esc(eos_id.ToString())));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(playersMutex);
				permissionPlayers[eos_id].TimedGroups.RemoveAt(groupIndex);
			}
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
		const LocalWrite write(*this);
		try
		{
			if (db_.query(fmt::format("INSERT INTO {} (TribeId) VALUES ({});", table_tribes_, tribeId)))
			{
				std::lock_guard<std::mutex> lg(tribesMutex);
				permissionTribes[tribeId] = CachedPermission("", "");
				return true;
			}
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
		const LocalWrite write(*this);
		if (!IsTribeExists(tribeId))
			AddTribe(tribeId);

		if (!IsGroupExists(group))
			return  "Group does not exist";

		// Pelayori 29-07-2025: Permissions::IsPlayerInGroup returns also timed permissions so we can't use it to determine if the player is permanently in the group.
		TArray<FString> groups = GetTribeGroups(tribeId, false);
		if (groups.Contains(group))
			return "Tribe was already added";

		try
		{
			groups.AddUnique(group);

			FString query_groups("");

			for (const FString& f : groups)
				query_groups += f + ",";

			const bool res = db_.query(fmt::format("UPDATE {} SET PermissionGroups = '{}' WHERE TribeId = {};", table_tribes_, Esc(query_groups.ToString()), tribeId));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(tribesMutex);
				permissionTribes[tribeId].Groups.Add(group);
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("UPDATE {} SET PermissionGroups = '{}' WHERE TribeId = {};", table_tribes_, Esc(new_groups.ToString()), tribeId));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(tribesMutex);
				permissionTribes[tribeId].Groups.Remove(group);
			}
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
		const LocalWrite write(*this);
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

		// Permissions::IsPlayerInGroup returns also timed permissions so we can't use it to determine if the player is permanently in the group.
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
					current_group->ExpireAtTime += secs;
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
			const bool res = db_.query(fmt::format("UPDATE {} SET TimedPermissionGroups = '{}' WHERE TribeId = {};", table_tribes_, Esc(new_groups.ToString()), tribeId));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(tribesMutex);
				permissionTribes[tribeId].TimedGroups = groups;
			}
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
		const LocalWrite write(*this);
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
			const bool res = db_.query(fmt::format("UPDATE {} SET TimedPermissionGroups = '{}' WHERE TribeId = {};", table_tribes_, Esc(new_groups.ToString()), tribeId));
			if (!res)
			{
				return "Unexpected DB error";
			}
			else
			{
				std::lock_guard<std::mutex> lg(tribesMutex);
				permissionTribes[tribeId].TimedGroups.RemoveAt(groupIndex);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return "Unexpected DB error";
		}

		return {};
	}

	bool Init() override
	{
		// Sync reads use their own connection. Init runs on the thread pool while the game thread writes through
		// db_, and a MySQL connection can't be shared between threads: daotk only locks around sending the query,
		// not around reading the result.
		std::lock_guard<std::mutex> lg(syncMutex_);
		if (!sync_db_open_)
		{
			sync_db_open_ = sync_db_.open(options_);
			if (!sync_db_open_)
			{
				Log::GetLog()->error("({} {}) Couldn't open the sync connection, keeping the current cache", __FILE__, __FUNCTION__);
				return true;
			}
		}

		return ReadAndApplySync();
	}

	std::optional<std::unordered_map<std::string, std::string>> InitGroups() override
	{
		std::unordered_map<std::string, std::string> pGroups;

		try
		{
			sync_db_.query(fmt::format("SELECT GroupName, Permissions FROM {};", table_groups_))
				.each([&pGroups](std::string groupName, std::string groupPermissions)
					{
						pGroups[groupName] = groupPermissions;
						return true;
					});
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
			sync_db_.query(fmt::format("SELECT EOS_Id, PermissionGroups, TimedPermissionGroups FROM {};", table_players_))
				.each([&pPlayers](std::string eos_id, std::string groups, std::string timedGroups)
					{
						pPlayers[FString(eos_id.c_str())] = CachedPermission(FString(groups.c_str()), FString(timedGroups.c_str()));
						return true;
					});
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
			sync_db_.query(fmt::format("SELECT TribeId, PermissionGroups, TimedPermissionGroups FROM {};", table_tribes_))
				.each([&pTribes](int tribeId, std::string groups, std::string timedGroups)
					{
						pTribes[tribeId] = CachedPermission(groups.c_str(), timedGroups.c_str());
						return true;
					});
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return std::nullopt;
		}

		return pTribes;
	}

	void upgradeDatabase(std::string db_name)
	{

	}

private:
	// Escapes a value for use inside '...' in a query (same set of characters as mysql_real_escape_string).
	static std::string Esc(const std::string& in)
	{
		std::string out;
		out.reserve(in.size());
		for (const char c : in)
		{
			switch (c)
			{
			case '\0': out += "\\0"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\\': out += "\\\\"; break;
			case '\'': out += "\\'"; break;
			case '"': out += "\\\""; break;
			case '\x1a': out += "\\Z"; break;
			default: out += c;
			}
		}
		return out;
	}

	daotk::mysql::connection db_;
	daotk::mysql::connection sync_db_;
	daotk::mysql::connect_options options_;
	std::mutex syncMutex_;
	bool sync_db_open_ = false;
	std::string table_players_;
	std::string table_tribes_;
	std::string table_groups_;
};
