#include "Hooks.h"
#include "CampaignFixes.h"
#include "LuaSymbols.h"
#include "StatsUnlock.h"
#include "LootSpin.h"
#include "StatsEditor.h"
#include "ReliableAckFix.h"

#if defined(_MSC_VER)
void* pOriginalGSFailure = nullptr;
#endif

namespace hooks {

#if SPOOF_RANKED
	// From Scropts-QOL: call sites of Mods_IsModsLoaded that must see "no mods".
	constexpr uintptr_t isModLoadedAddrs[] =
	{
		0x20EB3C4, 0x20EB3E4, 0x20EB324, 0x20EB2F4, 0x20EAD97,
		0x13E6A74, 0x15E7EDB, 0x15E87DB, 0x15EBAE9, 0x15F1F29,
		0x15F1FD9, 0x15F20A0, 0x15F7F60, 0x1A80D1D, 0x1A9AD29,
		0x1E9432B, 0x1E9C8AE, 0x1EA5669, 0x1EBF6CD, 0x20EAD5D,
	};

	uintptr_t GetCallsiteFromReturn(void* returnAddress)
	{
		uint8_t* ret = (uint8_t*)returnAddress;

		if (ret[-5] == 0xE8)
		{
			return (uintptr_t)(ret - 5);
		}

		for (int i = 1; i <= 16; i++)
		{
			if (ret[-i] == 0xE8)
			{
				return (uintptr_t)(ret - i);
			}
		}

		return (uintptr_t)returnAddress;
	}
#endif  // SPOOF_RANKED

	namespace functions
	{

		__int64 hkLiveInventory_GetItemQuantity(ControllerIndex_t controllerIndex, int itemId) {

			if (Protection::IsUnlockAllEnabled) {
				// Gobblegum ids, from /gamedata/loot/zmlootitems.csv.
				const bool isGum = itemId >= 1000000010 && itemId < 1000000200;
				return isGum ? Protection::SpoofGumCount : Protection::SpoofItemCount;
			}

			return LiveInventory_GetItemQuantity(controllerIndex, itemId);
		}

		bool hkLiveInventory_AreExtraSlotsPurchased(ControllerIndex_t controllerIndex) {

			if (Protection::IsUnlockAllEnabled) {
				return true;
			}

			return LiveInventory_AreExtraSlotsPurchased(controllerIndex);
		}

		// Caused uninstalled content to show as available.
		bool hkLiveInventory_IsValid(ControllerIndex_t controllerIndex) {

			if (Protection::IsUnlockAllEnabled) {
				return true;
			}

			return LiveInventory_IsValid(controllerIndex);
		}

		// Source: /gamedata/store/common/incentives.csv
		bool hkLiveEntitlements_IsEntitlementActiveForController(ControllerIndex_t controllerIndex, int incentiveId) {

			if (Protection::IsUnlockAllEnabled) {
				// Invalid / Duplicates
				if (incentiveId == 29 || incentiveId == 30 || incentiveId == 34) {
					return false;
				}
#if SPOOF_SKIP_CWL
				if (incentiveId == 21 || incentiveId == 22 || incentiveId == 23) {
					return false;
				}
#endif
				return true;
			}

			return LiveEntitlements_IsEntitlementActiveForController(controllerIndex, incentiveId);
		}

		bool hkUserHasLicenseForApp(__int64 mapInfo, __int64* userObj) {
			if (Protection::IsUnlockAllEnabled) {
				if (userObj)
				{
					*((BYTE*)userObj + 13) = 1;
					*((DWORD*)userObj + 4) |= 8u;
				}
				return true;
			}

			return UserHasLicenseForApp(mapInfo, userObj);
		}

		// With "friends only" on, invites to or from non-friends are ignored so
		// strangers cannot 'pull' us into lobbies.
		static bool IsBlockedByFriendsOnly(__int64 xuid)
		{
			return Protection::IsFriendsOnly && !Protection::IsFriendByXUIDUncached(xuid);
		}

		void hkLiveInvites_AcceptInvite(UINT controllerIndex, DWORD* message, __int64 recepientXUID)
		{
			if (IsBlockedByFriendsOnly(recepientXUID))
			{
				return;
			}
			return LiveInvites_AcceptInvite(controllerIndex, message, recepientXUID);
		}

		void hkLiveInvites_JoinMessageAction(UINT controllerIndex, DWORD* message, __int64 recepientXUID)
		{
			if (IsBlockedByFriendsOnly(recepientXUID))
			{
				return;
			}
			return LiveInvites_JoinMessageAction(controllerIndex, message, recepientXUID);
		}

		__int64 hkLiveInvites_SendJoinInfo(UINT controllerIndex, __int64 recepientXUID, __int64 a3)
		{
			if (IsBlockedByFriendsOnly(recepientXUID))
			{
				return 0;
			}
			return LiveInvites_SendJoinInfo(controllerIndex, recepientXUID, a3);
		}

		char hkUI_BrowserOpen(__int64 a1)
		{
			return 0;
		}

		bool hkLive_UserGetName(ControllerIndex_t controllerIndex, char* buf, int bufSize) {

			// Skip the original lookup and read the name straight from
			// Live_Base_UserGetName. Memset takes an unsigned size, so a
			// non-positive one has to be refused here, not passed through.
			if (!buf || bufSize <= 0)
			{
				return false;
			}
			Memset(buf, 0, bufSize);
			Live_Base_UserGetName((UINT8*)buf, bufSize, 1);

			return 1;
		}

		float hkflsomeWeirdCharacterIndex(__int64 a1, int a2, int a3) {

			// The original dereferences this slot unchecked.
			if (*(DWORD64*)(a1 + 24ll * a2 + 56)) {
				return flsomeWeirdCharacterIndex(a1, a2, a3);
			}
			return -1.0f;
		}

		bool hkCL_ConnectionlessCMD(int clientNum, netadr_t* from, msg_t* msg) {

			// The command being dispatched hangs off the thread's TLS block. If any link
			// of that chain is missing there is no command to vet, so drop the packet.
			const auto tls = Sys_GetTLS();
			auto v7 = tls ? *(int**)(tls + 24) : nullptr;
			if (!v7)
				return 1;
			auto v8 = *v7;
			auto argv = *(CHAR***)&v7[2 * v8 + 34];
			if (!argv || !*argv)
				return 1;
			const char* message = *argv;

			// From v2.04: campaign co-op needs requeststats.
			const char* mode = Com_SessionMode_GetModeName();
			if (mode && !Protection::I_stricmp(mode, "CP") &&
				(!Protection::I_stricmp(message, "requeststats") || !Protection::I_stricmp(message, "requeststats\n")))
			{
				return CL_ConnectionlessCMD(clientNum, from, msg);
			}

			// `error` carries a disconnect reason that the game formats into a
			// fixed-size buffer, so an oversized one can overrun it. Nothing
			// legitimate needs the room: a real payload is a localisation key
			// such as EXE_SERVERDISCONNECTREASON. Dropped rather than
			// truncated, so none of the sender's text reaches the formatter.
			// Only this command is capped. `print` plausibly formats the same
			// way, but that is unverified, and a cap on a handler that does not
			// need one would silently drop long legitimate output.
			constexpr std::uint32_t maxErrorPacketSize = 1024;
			if (msg && msg->cursize > maxErrorPacketSize &&
				!Protection::I_stricmp(message, "error"))
			{
				return 1;
			}

			// Filter packets, only allow legit packets through, block the rest
			if (contains_string(legit_packets, message)) {
				return CL_ConnectionlessCMD(clientNum, from, msg);
			}

			return 1;
		}

		const char* __fastcall hkCL_GetConfigString(std::int32_t configStringIndex)
		{

			constexpr std::string_view mspreload_command = "mspreload";
			constexpr int config_strings[] = { 3514, 3627 };

			auto mode = Com_SessionMode_GetModeName();
			if (mode && !Protection::I_stricmp(mode, "CP"))
			{
				return CL_GetConfigString(configStringIndex);
			}

			if (contains_number(config_strings, configStringIndex))
			{
				if (const char* config_string = CL_GetConfigString(configStringIndex); config_string && starts_with_icase(config_string, mspreload_command))
				{
					// Loadside attempt caught, return empty string to prevent crash
					CL_StoreConfigString(configStringIndex, "");
				}
			}

			return CL_GetConfigString(configStringIndex);
		}

		void hkLobbyMsgRW_PrintMessage()
		{
			// do nothing, bugged function
		}

		__int32 hkLobbyMsgRW_PrintDebugMessage()
		{
			return 0;
		}

		void hkExecLuaCMD()
		{
			// do nothing, bugged function
		}

		const char* hkSEH_ReplaceDirectiveInStringWithBinding(int localClientNum, const char* translatedString, char* finalString)
		{
			char input[4096];

			if (!translatedString)
			{
				translatedString = "";
			}

			const std::size_t length = strlen(translatedString);
			if (length >= sizeof(input) || !finalString)
			{
				return nullptr;
			}
			std::memcpy(input, translatedString, length + 1);

			// `^B<binding>^` is replaced with a button icon. One that is never
			// closed, or whose name is 64 bytes or more, is defused instead.
			for (std::size_t i = 0; i + 1 < length; i++)
			{
				if (input[i] != '^' || input[i + 1] != 'B')
				{
					continue;
				}
				const char* name = input + i + 2;
				const auto* close = static_cast<const char*>(std::memchr(name, '^', length - (i + 2)));
				if (close && close - name < 0x40)
				{
					i = close - input;
				}
				else
				{
					input[i] = '.';
					i++;
				}
			}

			auto tokenPos = strstr(input, "[{");
			while (tokenPos)
			{
				auto endTokenPos = strstr(tokenPos + 2, "}]");
				if (!endTokenPos || (endTokenPos - tokenPos) >= 0x100)
				{
					*tokenPos = '.';
					*(tokenPos + 1) = '.';
				}
				tokenPos = strstr(tokenPos + 2, "[{");
			}

			return SEH_ReplaceDirectiveInStringWithBinding(localClientNum, input, finalString);
		}

		__int64 hkqmemcpy(char* dest, char* source, __int32 size)
		{
			if (size < 0)
			{
				// A corrupt length: blank both ends instead of copying. Either pointer
				// can be NULL in the same corrupt call, so check before writing.
				if (dest)
					*dest = 0;
				if (source)
					*source = 0;
				return 0;
			}
			return qmemcpy(dest, source, size);
		}

		bool hkUI_DoModelStringReplacement(__int32 controllerIndex, char* element, const char* source, char* dest, unsigned int destSize)
		{
			// A UI model refresh is a main-thread moment in the frontend,
			// which is where a queued stats write belongs.
			stats_unlock::DrainPending();
			loot_spin::DrainPending();
#if T7_STATS_DUMP_ENABLED
			stats_editor::DrainPending();
#endif

			// Almost every string passes through here untouched, so look before
			// copying: one that fits and has no `$(` goes straight to the game
			// (what the copy below would have passed on, byte for byte) without
			// zeroing and filling 4 KB first.
			constexpr std::size_t kInputCapacity = 4096;
			if (source && strnlen(source, kInputCapacity) < kInputCapacity &&
				!strstr(source, "$("))
			{
				return UI_DoModelStringReplacement(controllerIndex, element,
					source, dest, destSize);
			}

			char input[kInputCapacity];
			const std::size_t length = t7::copy_string(input, source);

			// An unclosed `$(` is defused, and the string is then shown as-is.
			bool defused = false;
			for (std::size_t i = 0; i + 1 < length; i++)
			{
				if (input[i] != '$' || input[i + 1] != '(')
				{
					continue;
				}
				const auto* close = static_cast<const char*>(std::memchr(input + i + 2, ')', length - (i + 2)));
				if (close)
				{
					i = close - input;
				}
				else
				{
					defused = true;
					input[i] = '.';
					input[i + 1] = '.';
					i++;
				}
			}

			if (defused)
			{
				t7::copy_string(dest, destSize, input);
				return true;
			}

			return UI_DoModelStringReplacement(controllerIndex, element, input, dest, destSize);
		}

		const char* hkLobbyTypes_GetMsgTypeName(__int32 index)
		{
			if (index < -1 || index > MESSAGE_TYPE_DEMO_STATE)
			{
				return "invalid";
			}
			return LobbyTypes_GetMsgTypeName(index);
		}

		__int64 hkSys_VerifyPacketChecksum(const char* payload, __int32 payloadLen)
		{
			// The last two bytes are the body's checksum XORed with the network
			// password, so packets from peers on another password are rejected.
			if (payloadLen < 2)
			{
				return -1;
			}

			const __int32 bodyLen = payloadLen - 2;
			const auto received = *reinterpret_cast<const unsigned __int16*>(payload + bodyLen);
			const auto checksum = static_cast<unsigned __int16>(Sys_Checksum((unsigned __int8*)payload, bodyLen));
			const auto current = static_cast<unsigned __int16>(Protection::PrivatePassword[1]);
			const auto previous = static_cast<unsigned __int16>(Protection::PrivatePassword[0]);

			if (received == (checksum ^ current))
			{
				return bodyLen;
			}

			// For 1.5 s after a password change, packets still in flight under
			// the previous password are accepted too.
			if (GetTickCount64() <= static_cast<ULONGLONG>(Protection::PrivatePassword[2]) + 1500 &&
				received == (checksum ^ previous))
			{
				return bodyLen;
			}
			return -1;
		}

		unsigned __int16 hkSys_ChecksumCopy(const char* desta, const char* srca, __int32 length) {
			return Sys_ChecksumCopy(desta, srca, length) ^ static_cast<unsigned __int16>(Protection::PrivatePassword[1]);
		}

#if defined(_MSC_VER)
		// MSVC /GS failures would __fastfail; turn them into an access
		// violation so our exception handler can log them. GCC builds have no
		// /GS runtime, so there is nothing to hook there.
		void __report_gsfailure_hook(__int64 security_cookie) { *reinterpret_cast<volatile __int64*>(0x17) = 0; }
#endif

		const char* hkCOD_GetBuildTitle()
		{
			return ZBR_WINDOW_TEXT;
		}

		void hkLiveSteam_InitServer()
		{
		}

		bool hkLive_SystemInfo(int controllerIndex, int infoType, char* outputString, const int outputLen)
		{
			if (infoType)
			{
				return Live_SystemInfo(controllerIndex, infoType, outputString, outputLen);
			}
			t7::copy_string(outputString, outputLen > 0 ? static_cast<std::size_t>(outputLen) : 0, ZBR_VERSION_FULL);
			return true;
		}

		bool Global_InstantMessage(uintptr_t thisptr, unsigned __int64 sender_id, const char* sender_name, uintptr_t msg, unsigned int size)
		{
			return false; // Block all instant messages from this source
		}

		__int64 hkdwInstantDispatchMessage(__int64 senderXuid, unsigned int controllerIndex, const char* message, unsigned int messageSize)
		{
			if (!message)
				return 0;

			msg_t msg{};
			MSG_InitReadOnly(&msg, message, messageSize);
			MSG_BeginReading(&msg);

			BYTE packetType = 0;
			if (MSG_ReadByte(&msg) == '1')
			{
				packetType = MSG_ReadByte(&msg);
			}

			// `message` is the raw packet, not a msg_t: the game's own dispatcher
			// (Sep RVA 0x143A620) builds a local msg_t from (message, messageSize)
			// exactly as above, so every check below works on `msg`.
			switch (packetType)
			{
			case 0x65: // cbuf
			case 0x6D: // cbuf
				return 0;

			case 0x66: // join request
				// Always dropped, as ReadP2PPacket already does on the Steam
				// path. The game hands these to its own join-request handler
				// (Sep RVA 0xE71C20), not LobbyMsg_HandleIM, and a malformed one
				// crashes it, so nothing here would be safe to forward. (This used
				// to read msg_t fields off the raw packet: it dropped nearly every
				// join request by accident, and dereferenced a pointer taken from
				// the packet when the sender lined the bytes up.)
				return 0;

			case 0x68: // info request / response
				if (Protection::CheckPendingInfoRequests(senderXuid, &msg))
				{
					return 0;
				}
				break;

			default:
				break;
			}

			if (const auto size{ msg.cursize - msg.readcount }; size < 2048u)
			{
				char data[2048] = { 0 };
				MSG_ReadData(&msg, data, size);
				return LobbyMsg_HandleIM(0, senderXuid, data, size);
			}
			return 0;
		}

		__int64 __fastcall hkLivePresence_Serialize(__int64 a1, __int64 a2)
		{
			if (!a1 || !a2)
				return 0;

			int* packedPtr = *reinterpret_cast<int**>(a1 + 16);

			if (!packedPtr)
				return 0;

			int packed = *packedPtr;
			int count = (packed >> 2) & 0x1F;

			constexpr int maxPlayers = 18;

			if (count > maxPlayers)
			{
				int sanitized = packed;

				sanitized &= ~(0x1F << 2);
				sanitized |= (maxPlayers & 0x1F) << 2;

				*packedPtr = sanitized;
			}

			return LivePresence_Serialize(a1, a2);
		}

		// With a network password set, every lobby message carries two prefix
		// bytes derived from it; messages without the right prefix are dropped.
		using LobbyMsgWriteByte_t = void(__fastcall*)(__int64 lobbyMsg, unsigned char value);
		using LobbyMsgReadByte_t = unsigned char(__fastcall*)(__int64 lobbyMsg);

		bool hkLobbyMsgRW_PrepWriteMsg(__int64 lobbyMsg, __int64 data, int length, int msgType)
		{
			if (!LobbyMsgRW_PrepWriteMsg(lobbyMsg, data, length, msgType))
			{
				return false;
			}

			if (ZBR_PREFIX_BYTE)
			{
				const auto writeByte = reinterpret_cast<LobbyMsgWriteByte_t>(PTR_MSG_WriteByte);
				writeByte(lobbyMsg, ZBR_PREFIX_BYTE);
				writeByte(lobbyMsg, ZBR_PREFIX_BYTE2);
			}
			return true;
		}

		bool hkLobbyMsgRW_PrepReadMsg(__int64 lm)
		{
			if (!LobbyMsgRW_PrepReadMsg(lm))
			{
				return false;
			}

			if (!ZBR_PREFIX_BYTE)
			{
				return true;
			}

			const auto readByte = reinterpret_cast<LobbyMsgReadByte_t>(PTR_MSG_ReadByte);
			const auto prefix1 = readByte(lm);
			const auto prefix2 = readByte(lm);
			return prefix1 == ZBR_PREFIX_BYTE && prefix2 == ZBR_PREFIX_BYTE2;
		}

		// Lobby message fields that carry a LobbyType and must stay in range.
		static bool IsLobbyTypeKey(const char* key)
		{
			return !Protection::I_stricmp(key, "lobbytype")
				|| !Protection::I_stricmp(key, "srclobbytype")
				|| !Protection::I_stricmp(key, "destlobbytype");
		}

		bool hkLobbyMsgRW_PackageInt(LobbyMsg* lobbyMsg, const char* key, __int32* val)
		{
			const bool result = LobbyMsgRW_PackageInt(lobbyMsg, key, val);

			if (result && IsLobbyTypeKey(key) && (*val < LOBBY_TYPE_FIRST || *val > LOBBY_TYPE_LAST))
			{
				return false;
			}
			return result;
		}

		bool hkLobbyMsgRW_PackageUInt(LobbyMsg* lobbyMsg, const char* key, unsigned __int32* val)
		{
			if (!LobbyMsgRW_PackageUInt(lobbyMsg, key, val))
			{
				return false;
			}
			if (IsLobbyTypeKey(key))
			{
				return *val <= static_cast<unsigned __int32>(LOBBY_TYPE_LAST);
			}
			if (!Protection::I_stricmp(key, "datamask"))
			{
				if (*val == 0)
				{
					return false;
				}
				// Low 4 bits of this state word (sign-extended); while it is
				// zero, a datamask with bit 9 set is refused.
				const __int32 state = *(__int32*)REBASE(0x1686E874) << 28 >> 28;
				return state || !(*val & 512);
			}
			return true;
		}

		bool hkLobbyMsgRW_PackageUChar(LobbyMsg* lobbyMsg, const char* key, unsigned char* val)
		{
			bool result = LobbyMsgRW_PackageUChar(lobbyMsg, key, val);
			if (result && !Protection::I_stricmp(key, "nattype"))
			{
				if (*val > 4) // 4 is "unknown" which is the highest valid nat type
				{
					*val = 4;
				}
			}
			return result;
		}

		void TempBanClient(int clientNum)
		{
			char command[64]{};
			snprintf(command, sizeof(command), "tempBanClient %i\n", clientNum);
			Protection::Cbuf_AddText(0, command, 0);
		}

		// Re-implementation of CMD_MenuResponse_f / CMD_MenuResponseCached_f.
		// The originals can't be called through (Arxan pointer decryption), so
		// they are rebuilt here, minus some useless bits, plus a check that only
		// the host may end the game / kill the server.
		void HandleMenuResponse(char* ent, bool cached)
		{
			char mres[1024]{};
			char szMenuName[1024]{};

			const int nesting = *(__int32*)REBASE(0x1681BEB0);
			const int num_args = ((__int32*)REBASE(0x1681BF14))[nesting];

			if (num_args != 4)
			{
				t7::copy_string(mres, "bad");
			}
			else
			{
				SV_Cmd_ArgvBuffer(1, szMenuName, sizeof(szMenuName));
				if (atoi(szMenuName) != *(__int32*)REBASE(0x17679580))
				{
					return; // unamused (stale server id)
				}

				SV_Cmd_ArgvBuffer(2, szMenuName, sizeof(szMenuName));
				const int menuIndex = atoi(szMenuName);
				if (static_cast<unsigned int>(menuIndex) > 0x3Fu)
				{
					szMenuName[0] = 0;
				}
				else
				{
					t7::copy_string(szMenuName, BG_Cache_GetScriptMenuNameForIndex(0, menuIndex));
				}

				SV_Cmd_ArgvBuffer(3, mres, sizeof(mres));
				if (cached)
				{
					const auto eventIndex = static_cast<unsigned int>(atoi(mres));
					t7::copy_string(mres, BG_Cache_GetEventStringNameForIndex(0, eventIndex));
				}
			}

			if (!Protection::I_stricmp(mres, "badspawn"))
			{
				return;
			}

			const char* mode = Com_SessionMode_GetModeName();
			const bool isCampaign = mode && !Protection::I_stricmp(mode, "CP");
			const bool killServer = !Protection::I_stricmp(mres, "killserverpc");
			const bool endGame = !Protection::I_stricmp(mres, "endgame");
			const bool endRound = !Protection::I_stricmp(mres, "endround");
			const int clientNum = *(__int32*)ent;

			if (clientNum) // not host
			{
				const bool restartLevelZM = !Protection::I_stricmp(mres, "restart_level_zm");
				if (killServer || restartLevelZM || (!isCampaign && (endGame || endRound)))
				{
					// someone who is not host tried to end the game
					TempBanClient(clientNum);
					return;
				}
			}

			const bool campaignTransition = isCampaign && (endGame || endRound);
			if ((!killServer && !endGame && !endRound) || campaignTransition || LobbyHost_IsHost(1u))
			{
				Scr_AddString(0, mres);
				Scr_AddString(0, szMenuName);
				const __int32 thread = Scr_ExecEntThread(ent, (void*)*(__int64*)REBASE(0xA5A6810), 2);
				Scr_FreeThread(0, thread);
			}
			else
			{
				// someone who is not host tried to end the game
				TempBanClient(clientNum);
			}
		}

		void hkCMD_MenuReponse_f(char* ent)
		{
			HandleMenuResponse(ent, false);
		}

		void hk_CMD_MenuResponseCached_f(char* ent)
		{
			HandleMenuResponse(ent, true);
		}

		// UI model paths are dot-separated keys and the game copies each key
		// into a 64-byte buffer without a bounds check.
		bool IsSafeModelPath(const char* path)
		{
			if (!path)
			{
				return false;
			}

			int keySize = 0;
			for (const char* c = path; *c; ++c)
			{
				if (*c == '.')
				{
					keySize = 0;
				}
				else if (++keySize >= 64)
				{
					return false;
				}
			}
			return true;
		}

		__int32 hkUI_Model_GetModelFromPath_0(__int64 parentNodeIndex, const char* path)
		{
			return IsSafeModelPath(path) ? UI_Model_GetModelFromPath_0(parentNodeIndex, path) : 0;
		}

		__int32 hkUI_Model_GetModelFromPath(__int64 parentNodeIndex, const char* path)
		{
			return IsSafeModelPath(path) ? UI_Model_GetModelFromPath(parentNodeIndex, path) : 0;
		}

		__int32 hkUI_Model_CreateModelFromPath(__int64 parentNodeIndex, const char* path)
		{
			return IsSafeModelPath(path) ? UI_Model_CreateModelFromPath(parentNodeIndex, path) : 0;
		}

		__int32 hkUI_Model_AllocateNode(__int32 ancestorIndex, const char* path, bool persistent)
		{
			if (!path)
			{
				return 0;
			}
			if (!*(__int16*)REBASE(0x16293150)) // out of model paths to use (TODO: should we instead back this off and restart the UI?)
			{
				return 0;
			}
			if (strlen(path) >= 64)
			{
				return 0;
			}
			return UI_Model_AllocateNode(ancestorIndex, path, persistent);
		}

#if SPOOF_RANKED
		// From Scropts-QOL. Only hooked when the ranked spoof is built in: with
		// it off these would just call the original from ~20 call sites.
		bool hkMods_IsModsLoaded()
		{
			void* ret = T7_RETURN_ADDRESS();
			uintptr_t callsite = GetCallsiteFromReturn(ret);
			uintptr_t relativeCall = bo3::february_rva(callsite);

			for (auto addr : isModLoadedAddrs)
			{
				if (relativeCall == addr)
				{
					return false;
				}
			}

			return Mods_IsModsLoaded();
		}

		bool hkMods_IsModsLoaded_1()
		{
			return false;
		}
#endif  // SPOOF_RANKED

		// Watches a real factory spin so the arguments can be replayed later.
		// Passes everything through untouched.
		bool hkLoot_BuyCrate(int controllerIndex, int crateType, unsigned int currencyType)
		{
			const bool result = Loot_BuyCrate(controllerIndex, crateType, currencyType);
			loot_spin::Note(loot_spin::Call::BuyCrate, controllerIndex, crateType,
				currencyType, result);
			return result;
		}

		// The Zombies factory spends liquid divinium rather than buying a
		// crate, so this is the call a gobblegum spin actually makes.
		bool hkLoot_SpendVials(unsigned int controllerIndex, int vialCount)
		{
			const bool result = Loot_SpendVials(controllerIndex, vialCount);
			loot_spin::Note(loot_spin::Call::SpendVials,
				static_cast<int>(controllerIndex), vialCount, 0, result);
			return result;
		}

		bool hkMods_SubscribeUGC(__int64 a1)
		{
			if (!Protection::IsAutoInstallModsEnabled)
			{
				return false;
			}

			return Mods_SubscribeUGC(a1);
		}

	}

	namespace
	{
		// The copy must be long enough that every slot the game ever dispatches
		// through this object lands inside it; a shorter copy would read past
		// the array when the game calls a higher slot. The demonware lobby
		// vtable on this build has 51 methods: verified against the live object
		// in the September 2026 dump, where *(*(DW_LOBBY) + 1384) points at a
		// table of 51 consecutive code pointers (slots 0..50), with slot 51
		// being the next object's data, not a method. (It was 50 here before,
		// one short - slot 50 is a real method, so a dispatch through it read
		// past the copy.) Re-confirm the count against a new binary.
		constexpr std::size_t LobbyVTableSize = 51;
		constexpr std::size_t InstantMessageSlot = 192 / sizeof(uintptr_t);
		// The slot we overwrite has to be inside the copy, or the write below is
		// itself out of bounds.
		static_assert(InstantMessageSlot < LobbyVTableSize,
			"InstantMessageSlot must be inside the copied vtable");
		uintptr_t** g_lobbyVTableSlot = nullptr;
		uintptr_t* g_originalLobbyVTable = nullptr;
		uintptr_t g_lobbyVTableCopy[LobbyVTableSize] = {};
	}

	// Replaces the demonware lobby vtable with a copy whose instant-message
	// handler (slot 24) drops everything.
	void ApplyVMTHooks()
	{
		const auto ptr = *(uintptr_t*)DW_LOBBY;
		g_lobbyVTableSlot = *(uintptr_t***)(ptr + 1384);
		g_originalLobbyVTable = *g_lobbyVTableSlot;

		std::copy_n(g_originalLobbyVTable, LobbyVTableSize, g_lobbyVTableCopy);
		g_lobbyVTableCopy[InstantMessageSlot] = (uintptr_t)functions::Global_InstantMessage;
		*g_lobbyVTableSlot = g_lobbyVTableCopy;
	}

	void ApplyMemoryPatches()
	{
		// SL fix (nop out the calls to com_error)
		t7::patch_nop(REBASE(0x1964766), 5);
		t7::patch_nop(REBASE(0x19646A7), 5);

		// fix movsx issue with package readglob
		t7::patch_value<std::uint8_t>(REBASE(0x1EEACF2 + 1), 0xB7);

		t7::patch_value<std::uint8_t>(PTR_Cmp_TokenizeStringInternal, 0x2F);

		// process priority: above normal
		t7::patch_value<std::int32_t>(REBASE(0x22BC1CD), ABOVE_NORMAL_PRIORITY_CLASS);
		t7::patch_value<std::int32_t>(REBASE(0x22BC1D2), ABOVE_NORMAL_PRIORITY_CLASS);

		// movsx -> movzx
		t7::patch_value<std::uint8_t>(REBASE(0x1F21EF8), 0xB6);
		t7::patch_value<std::uint8_t>(REBASE(0x1CA4C84), 0xB6);
	}

#define T7_HOOK(rva, detour, original) CreateHook(REBASE(rva), detour, &original, #original)

	void ApplyHooks()
	{
		campaign_fixes::InstallHooks();
		lua_symbols::InstallHooks();
		reliable_ack_fix::InstallHooks();   // on by default; T7_ENABLE_RELIABLEACK_FIX=0 to disable

		using namespace functions;
		T7_HOOK(0x1EEA560, hkLobbyMsgRW_PrepWriteMsg, LobbyMsgRW_PrepWriteMsg);
		T7_HOOK(0x1EEB8D0, hkLobbyMsgRW_PrepReadMsg, LobbyMsgRW_PrepReadMsg);
		T7_HOOK(0x20E31C0, hkCOD_GetBuildTitle, COD_GetBuildTitle);
		T7_HOOK(0x1E016C0, hkLive_SystemInfo, Live_SystemInfo);
		T7_HOOK(0x1EDFA60, hkLobbyTypes_GetMsgTypeName, LobbyTypes_GetMsgTypeName);
		T7_HOOK(0x2BC4EB0, hkqmemcpy, qmemcpy);
		T7_HOOK(0x22C9650, hkflsomeWeirdCharacterIndex, flsomeWeirdCharacterIndex);
		T7_HOOK(0x221CE90, hkSEH_ReplaceDirectiveInStringWithBinding, SEH_ReplaceDirectiveInStringWithBinding);
		T7_HOOK(0x1EEA3E0, hkLobbyMsgRW_PackageInt, LobbyMsgRW_PackageInt);
		T7_HOOK(0x1EEA490, hkLobbyMsgRW_PackageUInt, LobbyMsgRW_PackageUInt);
		T7_HOOK(0x1EEA450, hkLobbyMsgRW_PackageUChar, LobbyMsgRW_PackageUChar);
		T7_HOOK(0x1F27400, hkUI_DoModelStringReplacement, UI_DoModelStringReplacement);
		T7_HOOK(0x1EA9C80, hkLiveSteam_InitServer, LiveSteam_InitServer);
		T7_HOOK(0x195F100, hkCMD_MenuReponse_f, CMD_MenuResponse_f);
		T7_HOOK(0x195EFA0, hk_CMD_MenuResponseCached_f, CMD_MenuResponseCached_f);
		T7_HOOK(0x200CF00, hkUI_Model_GetModelFromPath_0, UI_Model_GetModelFromPath_0);
		T7_HOOK(0x200D5B0, hkUI_Model_GetModelFromPath, UI_Model_GetModelFromPath);
		T7_HOOK(0x200CFC0, hkUI_Model_CreateModelFromPath, UI_Model_CreateModelFromPath);
		T7_HOOK(0x200CD00, hkUI_Model_AllocateNode, UI_Model_AllocateNode);
		T7_HOOK(0x211F5A0, hkSys_VerifyPacketChecksum, Sys_VerifyPacketChecksum);
		T7_HOOK(0x211F500, hkSys_ChecksumCopy, Sys_ChecksumCopy);
		T7_HOOK(0x1EEA940, hkLobbyMsgRW_PrintMessage, LobbyMsgRW_PrintMessage);
		T7_HOOK(0x1EEA680, hkLobbyMsgRW_PrintDebugMessage, LobbyMsgRW_PrintDebugMessage);
		T7_HOOK(0x1EF8A60, hkExecLuaCMD, ExecLuaCMD);
		T7_HOOK(0x1EBB200, hkLive_UserGetName, Live_UserGetName);
#if defined(_MSC_VER)
		CreateHook(reinterpret_cast<INT64>(&__report_gsfailure), __report_gsfailure_hook, &pOriginalGSFailure, "__report_gsfailure");
#endif
		T7_HOOK(0x143A620, hkdwInstantDispatchMessage, dwInstantDispatchMessage);
		T7_HOOK(0x134CD70, hkCL_ConnectionlessCMD, CL_ConnectionlessCMD);
		T7_HOOK(0x1E85450, hkLivePresence_Serialize, LivePresence_Serialize);
		T7_HOOK(0x1321130, hkCL_GetConfigString, CL_GetConfigString);
		T7_HOOK(0x20CB0C0, hkMods_SubscribeUGC, Mods_SubscribeUGC);
		T7_HOOK(0x1E19B30, hkLiveInvites_AcceptInvite, LiveInvites_AcceptInvite);
		T7_HOOK(0x1E724A0, hkLiveInvites_SendJoinInfo, LiveInvites_SendJoinInfo);
		T7_HOOK(0x1E72040, hkLiveInvites_JoinMessageAction, LiveInvites_JoinMessageAction);
		T7_HOOK(0x1EA4E30, hkUI_BrowserOpen, UI_BrowserOpen);
		T7_HOOK(0x1EAAD60, hkUserHasLicenseForApp, UserHasLicenseForApp);
		T7_HOOK(0x1DFCC60, hkLiveInventory_GetItemQuantity, LiveInventory_GetItemQuantity);
		T7_HOOK(0x1E06110, hkLiveEntitlements_IsEntitlementActiveForController, LiveEntitlements_IsEntitlementActiveForController);
		T7_HOOK(0x1DFC580, hkLiveInventory_AreExtraSlotsPurchased, LiveInventory_AreExtraSlotsPurchased);
		T7_HOOK(0x1DFDFE0, hkLiveInventory_IsValid, LiveInventory_IsValid);
#if SPOOF_RANKED
		T7_HOOK(0x20C8F60, hkMods_IsModsLoaded, Mods_IsModsLoaded);
		T7_HOOK(0x20C9AE0, hkMods_IsModsLoaded_1, Mods_IsModsLoaded_1);
#endif
		T7_HOOK(0x1E760B0, hkLoot_BuyCrate, Loot_BuyCrate);
		T7_HOOK(0x1E77490, hkLoot_SpendVials, Loot_SpendVials);

		MH_EnableHook(MH_ALL_HOOKS);
	}

#undef T7_HOOK

	void DestroyHooks()
	{
		MH_DisableHook(MH_ALL_HOOKS);

		if (g_lobbyVTableSlot && g_originalLobbyVTable)
		{
			*g_lobbyVTableSlot = g_originalLobbyVTable;
			g_lobbyVTableSlot = nullptr;
			g_originalLobbyVTable = nullptr;
		}
	}

}
