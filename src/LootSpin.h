#pragma once

// Factory spins.
//
// The gobblegum machine is a real purchase: the client asks the server, the
// server spends the currency and grants the item, and the result is recorded
// on the account. That is why spinning is worth automating and spoofing the
// inventory is not - a spoofed count only lives in this process, while a spin
// leaves you actually holding the gum.
//
// Two calls can be behind a spin:
//
//   Loot_BuyCrate(controller, crateType, currencyType)
//   Loot_SpendVials(controller, vialCount)
//
// Neither has constant arguments anywhere in the binary - the LUI bindings
// read them off the Lua stack - so the arguments are learned by watching a
// real spin. On this build the Zombies factory uses
// Loot_SpendVials(controller 0, vialCount 3).
//
// The replay only ever repeats a captured call, so it cannot invent a
// transaction the game would not otherwise make.

#include <string>

namespace loot_spin
{
	enum class Call
	{
		None,
		BuyCrate,
		SpendVials,
	};

	struct Capture
	{
		Call call = Call::None;
		int controllerIndex = 0;
		int firstArg = 0;            // crateType, or the vial count
		unsigned int secondArg = 0;  // currencyType; unused for vials
		bool succeeded = false;

		bool valid() const { return call != Call::None; }
	};

	// Called from the detours with what the game passed.
	void Note(Call call, int controllerIndex, int firstArg, unsigned int secondArg,
		bool succeeded);

	// The last spin seen this session.
	Capture Last();

	// Queues `count` replays of the captured spin, `intervalMs` apart. Safe
	// from any thread; a count of 0 cancels a run in progress.
	//
	// `intervalMs` is where the run starts, not where it stays: the game
	// refuses a spend while the one before it is still settling, so a refusal
	// doubles the pace and retries rather than ending the run. Only several
	// refusals in a row end it, which is what being out of divinium looks
	// like.
	bool RequestSpins(int count, int intervalMs);

	// Performs queued spins. Must be called on a game thread.
	void DrainPending();

	// Progress or outcome of the last run, for the settings window.
	std::string LastReport();
}
