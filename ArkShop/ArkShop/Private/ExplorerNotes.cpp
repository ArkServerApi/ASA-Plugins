#include "ExplorerNotes.h"

#include <algorithm>
#include <deque>
#include <unordered_map>
#include <unordered_set>

#include "ArkShop.h"
#include "Registrations.h"

namespace ArkShop::ExplorerNotes
{
	namespace
	{
		const FString timer_id = "ArkShopExplorerNotes";

		struct PendingNotes
		{
			std::deque<int> indices;
			std::deque<std::string> names;
			bool show_note = false;   // only when the player was given exactly one note
		};

		// Keyed by EOS id. Game thread only (chat and RCON callbacks, and the one-second timer).
		std::unordered_map<std::string, PendingNotes> pending;

		int NotesPerSecond()
		{
			constexpr int default_per_second = 10;
			const auto& general = ConfigSection(config, "General");
			const auto value = general.find("ExplorerNotesPerSecond");
			if (value == general.end() || !value->is_number_integer())
				return default_per_second;
			return std::clamp(value->get<int>(), 1, 100);
		}

		// Notes the server records itself, per map (Lost Colony, Dear Jane), from the config's
		// PerMapExplorerNotes: indices and named notes. The game data has these as bitfields on each
		// entry (bIsLostColony), but the entry struct's size isn't known here, so the list is in the config.
		struct PerMapNotes
		{
			std::unordered_set<int> indices;
			std::unordered_set<std::string> names;
		};

		PerMapNotes ReadPerMapNotes()
		{
			PerMapNotes per_map;
			const auto list = config.find("PerMapExplorerNotes");
			if (list == config.end() || !list->is_array())
				return per_map;
			for (const auto& note : *list)
			{
				if (note.is_number_integer())
					per_map.indices.insert(note.get<int>());
				else if (note.is_string())
					per_map.names.insert(note.get<std::string>());
			}
			return per_map;
		}

		void Tick()
		{
			try
			{
				if (pending.empty())
					return;

				UPrimalGameData* game_data = AsaApi::GetApiUtils().GetGameData();
				if (game_data == nullptr)
					return;

				const int note_count = game_data->ExplorerNoteEntriesField().Num();
				const int per_second = NotesPerSecond();
				const PerMapNotes per_map = ReadPerMapNotes();

				for (auto iter = pending.begin(); iter != pending.end();)
				{
					// A player who is offline keeps their notes queued until they are back on this server
					AShooterPlayerController* player = AsaApi::GetApiUtils().FindPlayerFromEOSID(FString(iter->first.c_str()));
					if (player == nullptr)
					{
						++iter;
						continue;
					}

					PendingNotes& notes = iter->second;
					std::vector<int> step;
					std::unordered_set<int> step_per_map;
					while (static_cast<int>(step.size()) < per_second && !notes.names.empty())
					{
						const std::string name = notes.names.front();
						notes.names.pop_front();
						const int index = game_data->GetNamedExplorerNoteIndex(FName(name.c_str(), EFindName::FNAME_Find));
						if (index < 0 || index >= note_count)
							Log::GetLog()->warn("Explorer note '{}' is not known to this server build; not given to {}", name, iter->first);
						else
						{
							step.push_back(index);
							if (per_map.names.count(name) != 0)
								step_per_map.insert(index);
						}
					}
					while (static_cast<int>(step.size()) < per_second && !notes.indices.empty())
					{
						const int index = notes.indices.front();
						notes.indices.pop_front();
						if (index < 0 || index >= note_count)
							Log::GetLog()->warn("Explorer note {} is outside this server's list ({} notes); not given to {}", index, note_count, iter->first);
						else
						{
							step.push_back(index);
							if (per_map.indices.count(index) != 0)
								step_per_map.insert(index);
						}
					}

					// Global explorer notes are kept in the player's own local profile, so the client does the
					// unlocking: a note chest calls UnlockExplorerNote on the locally controlled player.
					// Calling it on the server does nothing; ClientUnlockExplorerNote asks the client to do it.
					// One RPC per note, which is why a whole set at once can crash the client.
					const bool show = notes.show_note && step.size() == 1;
					auto global_notes = std::count_if(step.begin(), step.end(), [&step_per_map](int index) { return step_per_map.count(index) == 0; });
					for (const int index : step)
					{
						// Per-map notes are saved on the server. Save the client's profile on its last global note.
						// true: no explorer note XP buff for a note that was bought or given.
						if (step_per_map.count(index) != 0)
							player->ServerUnlockPerMapExplorerNote_Implementation(index, true, true);
						else
							player->ClientUnlockExplorerNote(index, show, --global_notes == 0);
					}

					if (notes.indices.empty() && notes.names.empty())
						iter = pending.erase(iter);
					else
						++iter;
				}
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({} {}) Unlocking queued explorer notes failed: {}", __FILE__, __FUNCTION__, exception.what());
			}
		}
	}

	void Init()
	{
		Registrations::Timer(timer_id, &Tick);
	}

	void Unload()
	{
		for (const auto& [eos_id, notes] : pending)
		{
			Log::GetLog()->warn("Unloading: {} explorer notes queued for {} were not given", notes.indices.size() + notes.names.size(), eos_id);
		}
		pending.clear();
	}

	void Queue(const FString& eos_id, const std::vector<int>& indices, const std::vector<std::string>& names, bool show_note)
	{
		if (indices.empty() && names.empty())
			return;

		PendingNotes& notes = pending[eos_id.ToString()];
		notes.show_note = notes.indices.empty() && notes.names.empty() && show_note && indices.size() + names.size() == 1;
		notes.indices.insert(notes.indices.end(), indices.begin(), indices.end());
		notes.names.insert(notes.names.end(), names.begin(), names.end());
	}
}
