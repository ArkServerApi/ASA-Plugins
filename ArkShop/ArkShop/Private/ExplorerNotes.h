#pragma once

#include <string>
#include <vector>

#include "Base.h"

namespace ArkShop::ExplorerNotes
{
	void Init();
	void Unload();

	/**
	 * \brief Queues explorer notes for a player. They are unlocked a few per second, not all at once:
	 * unlocking a large set in one go is known to crash clients.
	 * \param indices Explorer note indices (positions in the game's ExplorerNoteEntries)
	 * \param names Named explorer notes (for example DEARJANE_EXP_NOTE_1), looked up when given
	 * \param show_note Show the note to the player. Only used when exactly one note is given.
	 */
	void Queue(const FString& eos_id, const std::vector<int>& indices, const std::vector<std::string>& names, bool show_note);
}
