#include "json.hpp"

#include "Database/SqlLiteDB.h"
#include "Database/MysqlDB.h"
#include "thread_pool.hpp"

#include "Main.h"

#include <atomic>
#include <fstream>

#include "../Public/Permissions.h"

#include "Hooks.h"
#include "Helper.h"

#pragma comment(lib, "AsaApi.lib")

// Runs the background database sync. Created at the end of Load(), not as a global: its threads
// can't start while the loader lock is held, so a pool built during DLL load and torn down by a
// failed load would wait on them forever.
std::unique_ptr<thread_pool> pool;
namespace Permissions
{
	nlohmann::json config;
	time_t lastDatabaseSyncTime = time(0);
	int SyncFrequency = 60;
	bool HideAllPlayerSuccessMessages = false;
	bool SendMessagesAsNotification = false;
	float TextSize = 1.5f;
	float DisplayTime = 3.0f;

	// Converts an hours argument ("1.5") to whole seconds. Throws std::out_of_range for negative values
	// or anything over ten years, so the callers' catch reports it as a parsing error.
	long HoursToSeconds(const FString& hours_str)
	{
		const double hours = std::stod(*hours_str);
		if (!(hours >= 0.0) || hours > 87600.0)
			throw std::out_of_range("hours must be between 0 and 87600");
		return static_cast<long>(hours * 3600.0);
	}


	FTribeData* GetTribeData(AShooterPlayerController* playerController)
	{
		if (!playerController)
			return nullptr;

		auto playerState = reinterpret_cast<AShooterPlayerState*>(playerController->PlayerStateField().Get());
		if (playerState)
			return &playerState->MyTribeDataField();

		return nullptr;
	}

	TArray<FString> GetTribeDefaultGroups(FTribeData* tribeData)
	{
		TArray<FString> groups;
		if (tribeData)
		{
			auto world = AsaApi::GetApiUtils().GetWorld();
			auto tribeId = tribeData->TribeIDField();
			auto Tribemates = tribeData->MembersPlayerDataIDField();
			const auto& player_controllers = world->PlayerControllerListField();
			int tribematesOnline = 0;
			for (TWeakObjectPtr<APlayerController> player_controller : player_controllers)
			{
				AShooterPlayerController* pc = static_cast<AShooterPlayerController*>(player_controller.Get());
				if (pc)
				{
					auto playerId = pc->GetLinkedPlayerID();
					if (Tribemates.Contains(playerId))
						tribematesOnline++;
				}
			}
			groups.Add(FString::Format("TribeSize:{}", Tribemates.Num()));
			groups.Add(FString::Format("TribeOnline:{}", tribematesOnline));
		}
		return groups;
	}

	// AddPlayerToGroup
	std::optional<std::string> AddPlayerToGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		FString eos_id;

		const FString group = *parsed[2];

		try
		{
			eos_id = *parsed[1];
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}

		return AddPlayerToGroup(eos_id, group);
	}
	void HandlePlayerMessage(APlayerController* player_controller, auto result, auto message) {
		const auto shooter_controller = static_cast<AShooterPlayerController*>(player_controller);
		if (SendMessagesAsNotification && result.has_value()) {
			AsaApi::GetApiUtils().SendNotification(shooter_controller, FColorList::Red, TextSize, DisplayTime, nullptr, result.value().c_str());
		}
		else if (!SendMessagesAsNotification && result.has_value()) {
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, result.value().c_str());
		}
		else if (!HideAllPlayerSuccessMessages && SendMessagesAsNotification) {
			AsaApi::GetApiUtils().SendNotification(shooter_controller, FColorList::Green, TextSize, DisplayTime, nullptr, message);
		}
		else if (!HideAllPlayerSuccessMessages) {
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, message);
		}
	}

	void AddPlayerToGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = AddPlayerToGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully added player.");
	}

	void AddPlayerToGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = AddPlayerToGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully added player.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// RemovePlayerFromGroup

	std::optional<std::string> RemovePlayerFromGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		FString eos_id;

		const FString group = *parsed[2];

		try
		{
			eos_id = *parsed[1];
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}

		return RemovePlayerFromGroup(eos_id, group);
	}

	void RemovePlayerFromGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = RemovePlayerFromGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully removed player.");
	}

	void RemovePlayerFromGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = RemovePlayerFromGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully removed player.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// AddPlayerToTimedGroup
	std::optional<std::string> AddPlayerToTimedGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(3))
			return "Wrong syntax, Should be AddPlayerToTimedGroup eos_id hours delayHours";

		long secs = 0;
		long delaySecs = 0;
		const FString eos_id = *parsed[1];

		const FString group = *parsed[2];

		try
		{
			secs = HoursToSeconds(*parsed[3]);
			if (parsed.IsValidIndex(4)) {
				delaySecs = HoursToSeconds(*parsed[4]);
				secs += delaySecs;
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}
		if (secs < 0 || delaySecs < 0) {
			return "Wrong syntax, Should be AddPlayerToTimedGroup eos_id hours delayHours";
		}

		return AddPlayerToTimedGroup(eos_id, group, secs, delaySecs);
	}

	void AddPlayerToTimedGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = AddPlayerToTimedGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully added player to timed group.");
	}

	void AddPlayerToTimedGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = AddPlayerToTimedGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully added player to timed group.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// RemovePlayerFromTimedGroup
	std::optional<std::string> RemovePlayerFromTimedGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		const FString eos_id = *parsed[1];
		const FString group = *parsed[2];

		return RemovePlayerFromTimedGroup(eos_id, group);
	}

	void RemovePlayerFromTimedGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = RemovePlayerFromTimedGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully removed player from timed group.");

	}

	void RemovePlayerFromTimedGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = RemovePlayerFromTimedGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully removed player from timed group.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// AddTribeToGroup
	std::optional<std::string> AddTribeToGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		int tribe_id;

		const FString group = *parsed[2];

		try
		{
			tribe_id = std::stoi(*parsed[1]);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}

		return AddTribeToGroup(tribe_id, group);
	}

	void AddTribeToGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{


		auto result = AddTribeToGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully added tribe.");
	}

	void AddTribeToGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = AddTribeToGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully added tribe.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// RemoveTribeFromGroup
	std::optional<std::string> RemoveTribeFromGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		int tribe_id;

		const FString group = *parsed[2];

		try
		{
			tribe_id = std::stoi(*parsed[1]);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}

		return RemoveTribeFromGroup(tribe_id, group);
	}

	void RemoveTribeFromGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = RemoveTribeFromGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully removed tribe.");
	}

	void RemoveTribeFromGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = RemoveTribeFromGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully removed tribe.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// AddTribeToTimedGroup
	std::optional<std::string> AddTribeToTimedGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(3))
			return "Wrong syntax, Should be AddTribeToTimedGroup tribeId hours delayHours";

		long secs = 0;
		long delaySecs = 0;
		int tribe_id;

		const FString group = *parsed[2];

		try
		{
			tribe_id = std::stoi(*parsed[1]);
			secs = HoursToSeconds(*parsed[3]);
			if (parsed.IsValidIndex(4)) {
				delaySecs = HoursToSeconds(*parsed[4]);
				secs += delaySecs;
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}
		if (secs < 0 || delaySecs < 0) {
			return "Wrong syntax, Should be AddTribeToTimedGroup tribeId hours delayHours";
		}

		return AddTribeToTimedGroup(tribe_id, group, secs, delaySecs);
	}

	void AddTribeToTimedGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = AddTribeToTimedGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully added tribe to timed group.");
	}

	void AddTribeToTimedGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = AddTribeToTimedGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully added tribe to timed group.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// RemoveTribeFromTimedGroup
	std::optional<std::string> RemoveTribeFromTimedGroup(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		int tribe_id = 0;

		const FString group = *parsed[2];

		try
		{
			tribe_id = std::stoi(*parsed[1]);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "Parsing error";
		}

		return RemoveTribeFromTimedGroup(tribe_id, group);
	}

	void RemoveTribeFromTimedGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = RemoveTribeFromTimedGroup(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully removed tribe from timed group.");
	}

	void RemoveTribeFromTimedGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = RemoveTribeFromTimedGroup(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully removed tribe from timed group.");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// AddGroup

	std::optional<std::string> AddGroupCommand(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(1))
			return "Wrong syntax";

		const FString group = *parsed[1];

		return database->AddGroup(group);
	}

	void AddGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{


		auto result = AddGroupCommand(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully added group");
	}

	void AddGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = AddGroupCommand(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully added group");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// RemoveGroup

	std::optional<std::string> RemoveGroupCommand(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(1))
			return "Wrong syntax";

		const FString group = *parsed[1];

		return database->RemoveGroup(group);
	}

	void RemoveGroupCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = RemoveGroupCommand(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully removed group");
	}

	void RemoveGroupRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = RemoveGroupCommand(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully removed group");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// GroupGrantPermission

	std::optional<std::string> GroupGrantPermission(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		const FString group = *parsed[1];
		const FString permission = *parsed[2];

		return database->GroupGrantPermission(group, permission);
	}

	void GroupGrantPermissionCmd(APlayerController* player_controller, FString* cmd, bool)
	{


		auto result = GroupGrantPermission(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully granted permission");
	}

	void GroupGrantPermissionRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = GroupGrantPermission(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully granted permission");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// GroupRevokePermission

	std::optional<std::string> GroupRevokePermission(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(2))
			return "Wrong syntax";

		const FString group = *parsed[1];
		const FString permission = *parsed[2];

		return database->GroupRevokePermission(group, permission);
	}

	void GroupRevokePermissionCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		auto result = GroupRevokePermission(*cmd);
		HandlePlayerMessage(player_controller, result, "Successfully revoked permission");
	}

	void GroupRevokePermissionRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		auto result = GroupRevokePermission(rcon_packet->Body);
		if (!result.has_value())
			SendRconReply(rcon_connection, rcon_packet->Id, "Successfully revoked permission");
		else
			SendRconReply(rcon_connection, rcon_packet->Id, result.value().c_str());
	}

	// PlayerGroups
	std::string getTimeLeft(long long secs, int intervalsToShow) {
		long long days, hours, mins;
		std::string timeLeft = "";
		long long secsLeft = secs;
		int shown = 0;
		if (secsLeft > 0) {
			days = secsLeft / 86400;
			if (days > 0 && intervalsToShow > shown) {
				if (timeLeft.size() > 0) timeLeft += ", ";
				timeLeft += fmt::format("{} Day{}", days, (days > 1 ? "s" : ""));
				secsLeft -= days * 86400;
				shown++;
			}
			hours = secsLeft / 3600;
			if (hours > 0 && intervalsToShow > shown) {
				if (timeLeft.size() > 0) timeLeft += ", ";
				timeLeft += fmt::format("{} Hr{}", hours, (hours > 1 ? "s" : ""));
				secsLeft -= hours * 3600;
				shown++;
			}
			mins = secsLeft / 60;
			if (mins > 0 && intervalsToShow > shown) {
				if (timeLeft.size() > 0) timeLeft += ", ";
				timeLeft += fmt::format("{} Min{}", mins, (mins > 1 ? "s" : ""));
				secsLeft -= mins * 60;
				shown++;
			}
			if (secsLeft > 0 && intervalsToShow > shown) {
				if (timeLeft.size() > 0) timeLeft += ", ";
				timeLeft += fmt::format("{} Sec{}", secsLeft, (secsLeft > 1 ? "s" : ""));
				shown++;
			}
		}
		return timeLeft;
	}

	FString GetTribeGroupsStr(FString tribeDefaults, int tribe_id, bool forChat) {
		if (!database->IsTribeExists(tribe_id))
			return "";

		CachedPermission permissions = database->HydrateTribeGroups(tribe_id);

		FString groups_str = tribeDefaults;
		for (int32 Index = 0; Index != permissions.Groups.Num(); ++Index) {
			if (groups_str.Len() > 0) groups_str += ", ";
			groups_str += permissions.Groups[Index];
		}
		auto nowSecs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();

		for (int32 Index = 0; Index != permissions.TimedGroups.Num(); ++Index) {
			const TimedGroup& current_group = permissions.TimedGroups[Index];
			if (current_group.ExpireAtTime <= nowSecs) continue;
			if (groups_str.Len() > 0)
				groups_str += "\n";
			groups_str += current_group.GroupName;
			if (current_group.DelayUntilTime > 0 && current_group.DelayUntilTime > nowSecs) {
				auto diff = current_group.DelayUntilTime - nowSecs;
				groups_str += FString::Format(" - Activates in {}", getTimeLeft(diff, 2));
			}
			else if (current_group.ExpireAtTime > nowSecs) {
				auto diff = current_group.ExpireAtTime - nowSecs;
				groups_str += FString::Format(" - Ends in {}", getTimeLeft(diff, 2));
			}
		}
		if (groups_str.Len() > 0) {
			if (forChat) {
				groups_str = FString::Format("<RichColor Color=\"0.91, 0.85 , 0.09, 1\">Tribe Permissions: </>{}", groups_str.ToString());
			}
			else {
				groups_str = FString::Format("Tribe Permissions: {}", groups_str.ToString());
			}
		}
		return groups_str;
	}

	FString GetPlayerGroupsStr(const FString eos_id, bool forChat) {
		if (!database->IsPlayerExists(eos_id))
			return "";

		CachedPermission permissions = database->HydratePlayerGroups(eos_id);

		FString groups_str;
		for (const FString& current_group : permissions.Groups)
		{
			if (groups_str.Len() > 0) groups_str += ", ";
			groups_str += current_group;
		}
		auto nowSecs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();

		for (const TimedGroup& current_group : permissions.TimedGroups)
		{
			if (current_group.ExpireAtTime < nowSecs) continue;
			if (groups_str.Len() > 0)
				groups_str += "\n";
			groups_str += current_group.GroupName;
			if (current_group.DelayUntilTime > 0 && current_group.DelayUntilTime > nowSecs)
			{
				auto diff = current_group.DelayUntilTime - nowSecs;
				groups_str += FString::Format(" - Activates in {}", getTimeLeft(diff, 2));
			}
			else if (current_group.ExpireAtTime > nowSecs)
			{
				auto diff = current_group.ExpireAtTime - nowSecs;
				groups_str += FString::Format(" - Ends in {}", getTimeLeft(diff, 2));
			}
		}

		// Add the tribe groups of this player's own tribe (only known while they're online).
		AShooterPlayerController* shooter_pc = AsaApi::GetApiUtils().FindPlayerFromEOSID(eos_id);
		if (FTribeData* tribeData = Permissions::GetTribeData(shooter_pc))
		{
			const auto tribeId = tribeData->TribeIDField();
			if (tribeId > 0)
			{
				FString defaults = "";
				for (const auto& tribeGroup : GetTribeDefaultGroups(tribeData))
				{
					if (defaults.Len() > 0) defaults += ", ";
					defaults += tribeGroup;
				}
				FString tribeStr = GetTribeGroupsStr(defaults, tribeId, forChat);
				if (groups_str.Len() > 0 && tribeStr.Len() > 0)
					groups_str += "\n";
				groups_str += tribeStr;
			}
		}

		return groups_str;
	}

	FString PlayerGroups(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(1))
			return "";

		FString eos_id;

		try
		{
			eos_id = *parsed[1];
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "";
		}

		return GetPlayerGroupsStr(eos_id, false);
	}

	void PlayerGroupsCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const FString result = PlayerGroups(*cmd);
		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::White, *result);
	}

	void PlayerGroupsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		const FString result = PlayerGroups(rcon_packet->Body);
		SendRconReply(rcon_connection, rcon_packet->Id, *result);
	}

	// TribeGroups
	FString TribeGroups(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(1))
			return "";

		int tribe_id;

		try
		{
			tribe_id = std::stoi(*parsed[1]);
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
			return "";
		}

		return GetTribeGroupsStr("", tribe_id, false);
	}

	void TribeGroupsCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const FString result = TribeGroups(*cmd);
		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::White, *result);
	}

	void TribeGroupsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		const FString result = TribeGroups(rcon_packet->Body);
		SendRconReply(rcon_connection, rcon_packet->Id, *result);
	}

	// GroupPermissions

	FString GroupPermissions(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (!parsed.IsValidIndex(1))
			return "";

		const FString group = *parsed[1];

		TArray<FString> permissions = database->GetGroupPermissions(group);

		FString permissions_str;

		for (const FString& current_perm : permissions)
		{
			permissions_str += current_perm + ",";
		}

		if (!permissions_str.IsEmpty())
			permissions_str.RemoveAt(permissions_str.Len() - 1);

		return permissions_str;
	}

	void GroupPermissionsCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const FString result = GroupPermissions(*cmd);
		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::White, *result);
	}

	void GroupPermissionsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		const FString result = GroupPermissions(rcon_packet->Body);
		SendRconReply(rcon_connection, rcon_packet->Id, *result);
	}

	// ListGroups

	FString ListGroups()
	{
		FString groups;

		int i = 1;

		TArray<FString> all_groups = database->GetAllGroups();
		for (const auto& group : all_groups)
		{
			FString permissions;

			TArray<FString> group_permissions = database->GetGroupPermissions(group);
			for (const auto& permission : group_permissions)
			{
				permissions += permission + L"; ";
			}

			groups += FString::Format(L"{0}) {1} - {2}\n", i++, group.ToString(), permissions.ToString());
		}

		return groups;
	}

	void ListGroupsCmd(APlayerController* player_controller, FString* cmd, bool)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const FString result = ListGroups();
		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::White, *result);
	}

	void ListGroupsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld*)
	{
		const FString result = ListGroups();
		SendRconReply(rcon_connection, rcon_packet->Id, *result);
	}

	// Chat commands

	void ShowMyGroupsChat(AShooterPlayerController* player_controller, FString*, int, int)
	{
		FString eos_id;
		player_controller->GetUniqueNetIdAsString(&eos_id);

		FString groups_str = GetPlayerGroupsStr(*eos_id, true);

		AsaApi::GetApiUtils().SendChatMessage(player_controller, L"Permissions", *groups_str);
	}

	std::atomic<bool> syncInProgress{ false };
	std::atomic<bool> syncRetryPending{ false };

	void DatabaseSync()
	{
		if (!pool || (!syncRetryPending && difftime(time(0), lastDatabaseSyncTime) < SyncFrequency))
			return;

		bool expected = false;
		if (!syncInProgress.compare_exchange_strong(expected, true))
			return;

		lastDatabaseSyncTime = time(0);
		syncRetryPending = false;
		pool->push_task([]()
		{
			try
			{
				syncRetryPending = !database->Init();
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error("Permissions database sync failed: {}", error.what());
			}
			syncInProgress = false;
		});
	}

	// Reads config.json. On failure, logs why and returns false, leaving the current settings untouched.
	bool ReadConfig()
	{
		nlohmann::json loaded;
		try
		{
			std::ifstream file{ GetConfigPath() };
			if (!file.is_open())
			{
				Log::GetLog()->error("Can't open config.json");
				return false;
			}
			file >> loaded;
			if (!loaded.is_object())
			{
				Log::GetLog()->error("config.json must contain a JSON object");
				return false;
			}

			const bool hideAll = loaded.value("HideAllPlayerSuccessMessages", false);
			const bool asNotification = loaded.value("SendMessagesAsNotification", false);
			const float textSize = loaded.value("TextSize", 1.5f);
			const float displayTime = loaded.value("DisplayTime", 3.0f);

			config = std::move(loaded);
			HideAllPlayerSuccessMessages = hideAll;
			SendMessagesAsNotification = asNotification;
			TextSize = textSize;
			DisplayTime = displayTime;
			return true;
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->error("Can't read config.json: {}", error.what());
			return false;
		}
	}

	void ReloadConfig(APlayerController* player_controller, FString* /*unused*/, bool /*unused*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		if (!ReadConfig())
		{
			AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Failed to reload config, kept the current settings");
			return;
		}

		AsaApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Reloaded config");
	}

	void ReloadConfigRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		if (!ReadConfig())
		{
			reply = "Failed to reload config, kept the current settings (see the Permissions log)";
			rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
			return;
		}

		reply = "Reloaded config";
		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	void Load()
	{
		Log::Get().Init("Permission");

		if (!ReadConfig())
			throw std::runtime_error("Permissions requires a readable, valid config.json");

		SyncFrequency = config.value("ClusterSyncTime", 60);
		if (SyncFrequency < 20)
			SyncFrequency = 20;

		if (config.value("UseMysql", false))
		{
			database = std::make_unique<MySql>(
				config.value("MysqlHost", ""),
				config.value("MysqlUser", ""),
				config.value("MysqlPass", ""),
				config.value("MysqlDB", ""),
				config.value("MysqlPort", 3306),
				config.value("MysqlPlayersTable", "Players"),
				config.value("MysqlGroupsTable", "PermissionGroups"),
				config.value("MysqlTribesTable", "TribePermissions"));
		}
		else
			database = std::make_unique<SqlLite>(config.value("DbPathOverride", ""));

		database->Init();
		lastDatabaseSyncTime = time(0);

		Hooks::Init();

		AsaApi::GetCommands().AddConsoleCommand("Permissions.Add", &AddPlayerToGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.Remove", &RemovePlayerFromGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.RemoveTimed", &RemovePlayerFromTimedGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.AddTimed", &AddPlayerToTimedGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.AddGroup", &AddGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.RemoveGroup", &RemoveGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.Grant", &GroupGrantPermissionCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.Revoke", &GroupRevokePermissionCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.PlayerGroups", &PlayerGroupsCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.GroupPermissions", &GroupPermissionsCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.ListGroups", &ListGroupsCmd);

		AsaApi::GetCommands().AddConsoleCommand("Permissions.AddTribe", &AddTribeToGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.RemoveTribe", &RemoveTribeFromGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.RemoveTribeTimed", &RemoveTribeFromTimedGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.AddTribeTimed", &AddTribeToTimedGroupCmd);
		AsaApi::GetCommands().AddConsoleCommand("Permissions.TribeGroups", &TribeGroupsCmd);

		AsaApi::GetCommands().AddRconCommand("Permissions.Add", &AddPlayerToGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.Remove", &RemovePlayerFromGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.AddTimed", &AddPlayerToTimedGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.RemoveTimed", &RemovePlayerFromTimedGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.AddGroup", &AddGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.RemoveGroup", &RemoveGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.Grant", &GroupGrantPermissionRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.Revoke", &GroupRevokePermissionRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.PlayerGroups", &PlayerGroupsRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.GroupPermissions", &GroupPermissionsRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.ListGroups", &ListGroupsRcon);

		AsaApi::GetCommands().AddRconCommand("Permissions.AddTribe", &AddTribeToGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.RemoveTribe", &RemoveTribeFromGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.AddTribeTimed", &AddTribeToTimedGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.RemoveTribeTimed", &RemoveTribeFromTimedGroupRcon);
		AsaApi::GetCommands().AddRconCommand("Permissions.TribeGroups", &TribeGroupsRcon);

		AsaApi::GetCommands().AddConsoleCommand("Permissions.Reload", &ReloadConfig);
		AsaApi::GetCommands().AddRconCommand("Permissions.Reload", &ReloadConfigRcon);

		AsaApi::GetCommands().AddChatCommand("/groups", &ShowMyGroupsChat);

		AsaApi::GetCommands().AddOnTimerCallback("DatabaseSync", &DatabaseSync);

		pool = std::make_unique<thread_pool>();
		pool->sleep_duration = 20000; // "if not set, default is 1ms which is overkill and will increase cpu usage a lot" - @Lethal 2021
	}
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		// An exception must not escape DllMain. Returning FALSE makes the plugin fail to load cleanly. This is safe
		// only because Load() creates the thread pool last, so a failure leaves no threads behind to join.
		try
		{
			Permissions::Load();
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->error("Permissions failed to start: {}", error.what());
			return FALSE;
		}
		catch (...)
		{
			return FALSE;
		}
		break;
	case DLL_PROCESS_DETACH:
		break;
	}
	return TRUE;
}
