#include "Hooks.h"
#include "CampaignFixes.h"
#include "LuaSymbols.h"
#include "StatsUnlock.h"
#include "LootSpin.h"
#include "StatsEditor.h"
#include "ReliableAckFix.h"
#include "ReportLog.h"

#if defined(_MSC_VER)
void* pOriginalGSFailure = nullptr;
#endif

namespace hooks {

	// IP privacy. Ported from Scroptss/T7Patch-src 937317d ("Add IP Spoofing"). BO3 hands
	// every lobby member's real address to Demonware and to the other players in
	// the lobby. These three hooks zero every private, loopback, link-local or
	// CGNAT address in the outgoing copies: those describe the local network
	// and are no use to anyone outside it.
	//
	// The public address is deliberately left alone; replacing it makes every
	// lobby unjoinable: BO3 is peer to peer, so the info response, the invite
	// and the Demonware session copy are exactly how another player finds the
	// address to send their join to.
	// Nobody who can join is kept from the address anyway - it is the source
	// of every packet we send them.
	//
	// Each one edits a private copy and leaves the game's own buffer untouched,
	// and each only fires when its caller is the exact call site this was
	// reverse engineered against, so no other user of these functions is
	// affected. Addresses belonging to other players are left alone - only what
	// we send about ourselves is rewritten.
	namespace ip_privacy
	{
		// February2026 RVAs; bo3::address() shifts them for the September build.
		// All nine were checked against a September full dump: the prologues
		// match and each call site really does reach its function.
		constexpr std::uintptr_t senderRva = 0x1ED8680;               // LobbySendMemberInfo
		constexpr std::uintptr_t senderCallRva = 0x1ED8C6C;
		constexpr std::uintptr_t serializeRva = 0x2887EF0;            // CommonAddr serialize
		constexpr std::uintptr_t serializeCallRva = 0x28F1517;
		constexpr std::uintptr_t lobbyStateSerializeCallRva = 0x1EE9F67;
		constexpr std::uintptr_t inviteSerializeCallRva = 0x1E72572;
		constexpr std::uintptr_t localXuidRva = 0x1EBAD60;            // is-this-XUID-ours
		constexpr std::uintptr_t infoSendRva = 0x1ED3D20;             // LobbySendInfoResponse
		constexpr std::uintptr_t infoSendCallRva = 0x1ED6488;

		// A serialized address blob is 0x25 bytes, confirmed by reading the
		// serializer: it loops `cmp edi, 5` over the candidate array at
		// common+0x10 writing six bytes each (4-byte IPv4 + 2-byte port), so
		// slots 0..4 fill 0x00..0x1D; then it serializes one more address from
		// common+0x20 into the same buffer, which lands at 0x1E and is the
		// public one; then it appends a single byte from common+0xA8 at 0x24.
		// Nothing precedes slot 0 - a leading count byte would have put every
		// offset here out by one.
		constexpr std::size_t addressSlots = 5;
		constexpr std::size_t addressSlotSize = 6;
		constexpr std::size_t ipv4Offset = 0x1E;
		constexpr std::size_t addressBlobSize = 0x25;
		// Each of these was read out of the September dump rather than trusted.
		// The two messages are not flat buffers that get sent: each is an object
		// that a serializer walks field by field into the packet, so the offsets
		// below are the ones those serializers use.
		constexpr std::size_t memberSize = 0x518;
		// 0x1ED9030: `lea r8, [rcx+0x4ed]`, `mov r9d, 0x25`, PackageGlob.
		constexpr std::size_t memberAddressOffset = 0x4ED;
		constexpr std::size_t infoMessageSize = 0x150;
		// 0x1ED5B40: `lea rcx, [rax+rax*4]`, `shl rcx, 5` (x0xA0),
		// `add rcx, 0x10`, `cmp edi, 2`.
		constexpr std::size_t infoFirstLobby = 0x10;
		constexpr std::size_t infoLobbySize = 0xA0;
		constexpr std::size_t infoLobbyCount = 2;
		// 0x1ED2C70: `lea r8, [rsi+8]` PackageXuid, `lea r8, [rsi+0x49]` with
		// `mov r9d, 0x25` PackageGlob, and `cmp byte ptr [rsi], 0` for the
		// per-record valid flag the detour reads as lobby[0].
		constexpr std::size_t infoHostXuid = 0x08;
		constexpr std::size_t infoAddress = 0x49;

		// Every blob sits whole inside the copy that holds it, and the redaction
		// loop stops short of the public address.
		static_assert(ipv4Offset + 4 <= addressBlobSize);
		static_assert(addressSlots * addressSlotSize <= ipv4Offset);
		static_assert(memberAddressOffset + addressBlobSize <= memberSize);
		static_assert(infoAddress + addressBlobSize <= infoLobbySize);
		static_assert(infoFirstLobby + (infoLobbyCount - 1) * infoLobbySize +
			infoAddress + addressBlobSize <= infoMessageSize);

		using tLobbySendMemberInfo = bool(__fastcall*)(ControllerIndex_t, NetChanMsgType_e,
			LobbyModule, netadr_t, std::uint64_t, void*);
		using tCommonAddrSerialize = void(__fastcall*)(const void*, char*);
		using tLobbySendInfoResponse = bool(__fastcall*)(int, const std::uint64_t*, int, void*);

		tLobbySendMemberInfo LobbySendMemberInfo = nullptr;
		tCommonAddrSerialize CommonAddrSerialize = nullptr;
		tLobbySendInfoResponse LobbySendInfoResponse = nullptr;

		inline std::uintptr_t Addr(std::uintptr_t februaryRva)
		{
			return static_cast<std::uintptr_t>(REBASE(februaryRva));
		}

		// Where a five-byte `call` at februaryRva returns to.
		inline std::uintptr_t CallSite(std::uintptr_t februaryRva)
		{
			return Addr(februaryRva) + 5;
		}

		inline bool IsLocalXuid(std::uint64_t xuid)
		{
			return reinterpret_cast<bool(__fastcall*)(std::uint64_t)>(Addr(localXuidRva))(xuid);
		}

		// RFC 1918 private, RFC 6598 carrier-grade NAT, loopback and
		// link-local. Every one of them describes the local network or the
		// ISP's NAT layout and is no use to anyone outside it.
		inline bool IsPrivateIpv4(const unsigned char* ip)
		{
			return ip[0] == 10 ||
				(ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
				(ip[0] == 192 && ip[1] == 168) ||
				(ip[0] == 169 && ip[1] == 254) ||
				(ip[0] == 100 && ip[1] >= 64 && ip[1] <= 127) ||
				ip[0] == 127;
		}

		void RedactPrivateSlots(char* blob)
		{
			for (std::size_t i = 0; i < addressSlots; ++i)
			{
				auto p = reinterpret_cast<unsigned char*>(blob) + i * addressSlotSize;
				if (IsPrivateIpv4(p))
				{
					memset(p, 0, 4);
				}
			}
		}

		// memberSize and infoMessageSize carry no size immediate in either
		// function, so they were confirmed from the callers' unwind data instead
		// (.pdata RUNTIME_FUNCTION + UNWIND_INFO, read out of a September dump):
		//
		//   LobbySendMemberInfo's caller   (live rva 0x1ED83F0) allocates 0x5A0
		//     and passes the message at rsp+0x70, so 0x530 bytes are available
		//     and memberSize is 0x518.
		//   LobbySendInfoResponse's caller (live rva 0x1ED5C20) allocates 0x190
		//     and passes the message at rsp+0x30, so 0x160 bytes are available
		//     and infoMessageSize is 0x150.
		//
		// Both copies therefore read inside the caller's own committed frame and
		// cannot run off the end of a page; and since each detour only fires when
		// the return address is that exact caller, the message cannot be anything
		// else.

		// NOTE for all three detours: T7_RETURN_ADDRESS() is expanded directly in
		// the detour body on purpose. Behind a helper function it would report
		// the helper's caller whenever the compiler declined to inline it, which
		// is a silently wrong answer rather than a build error.
		bool __fastcall hkLobbySendMemberInfo(ControllerIndex_t controller, NetChanMsgType_e channel,
			LobbyModule module, netadr_t address, std::uint64_t xuid, void* message)
		{
			const auto from = reinterpret_cast<std::uintptr_t>(T7_RETURN_ADDRESS());
			if (message && from == CallSite(senderCallRva) && !IsLocalXuid(xuid))
			{
				alignas(8) unsigned char copy[memberSize];
				memcpy(copy, message, sizeof(copy));
				auto blob = reinterpret_cast<char*>(copy) + memberAddressOffset;
				RedactPrivateSlots(blob);
				return LobbySendMemberInfo(controller, channel, module, address, xuid, copy);
			}
			return LobbySendMemberInfo(controller, channel, module, address, xuid, message);
		}

		void __fastcall hkCommonAddrSerialize(const void* common, char* buffer)
		{
			const auto from = reinterpret_cast<std::uintptr_t>(T7_RETURN_ADDRESS());
			CommonAddrSerialize(common, buffer);
			if (!buffer)
			{
				return;
			}

			const bool lobbyState = from == CallSite(lobbyStateSerializeCallRva);
			const bool invite = from == CallSite(inviteSerializeCallRva);
			const bool serialize = from == CallSite(serializeCallRva);
			if (!lobbyState && !invite && !serialize)
			{
				return;
			}

			RedactPrivateSlots(buffer);
		}

		bool __fastcall hkLobbySendInfoResponse(int controller, const std::uint64_t* recipients,
			int count, void* message)
		{
			const auto from = reinterpret_cast<std::uintptr_t>(T7_RETURN_ADDRESS());
			// The dump shows this call site passing `mov r8d, 1`, so one
			// recipient is the shape this was written against; anything else is
			// a message we do not understand and leave alone.
			if (!message || from != CallSite(infoSendCallRva) || !recipients || count != 1 ||
				!recipients[0] || IsLocalXuid(recipients[0]))
			{
				return LobbySendInfoResponse(controller, recipients, count, message);
			}

			alignas(8) unsigned char copy[infoMessageSize];
			memcpy(copy, message, sizeof(copy));
			for (std::size_t i = 0; i < infoLobbyCount; ++i)
			{
				auto lobby = copy + infoFirstLobby + i * infoLobbySize;
				std::uint64_t hostXuid;
				memcpy(&hostXuid, lobby + infoHostXuid, sizeof(hostXuid));
				// Only lobbies we are hosting - the only address here that is
				// ours to rewrite.
				if (!lobby[0] || !IsLocalXuid(hostXuid))
				{
					continue;
				}
				auto blob = reinterpret_cast<char*>(lobby + infoAddress);
				RedactPrivateSlots(blob);
			}
			return LobbySendInfoResponse(controller, recipients, count, copy);
		}

		// Is `site` a five-byte `call target`?
		bool MatchesCall(std::uintptr_t site, std::uintptr_t target)
		{
			const auto p = reinterpret_cast<const unsigned char*>(site);
			if (p[0] != 0xE8)
			{
				return false;
			}
			std::int32_t displacement;
			memcpy(&displacement, p + 1, sizeof(displacement));
			return site + 5 + static_cast<std::int64_t>(displacement) == target;
		}

		// The four prologues, plus proof that each call site really does call the
		// function it is supposed to reach. These hooks edit live outgoing lobby
		// traffic at hardcoded structure offsets, so if the game ever moves under
		// us the feature has to stay off rather than corrupt packets.
		bool SignaturesMatch()
		{
			static const unsigned char senderBytes[] =
				{ 0x40, 0x53, 0x55, 0x56, 0x57, 0xB8, 0xC8, 0x00, 0x02, 0x00 };
			static const unsigned char serializerBytes[] =
				{ 0x40, 0x55, 0x56, 0x57, 0x48, 0x81, 0xEC, 0xE0, 0x00, 0x00, 0x00 };
			static const unsigned char localBytes[] =
				{ 0x48, 0x8B, 0xD1, 0x48, 0x85, 0xC9, 0x74, 0x1F };
			static const unsigned char infoBytes[] =
				{ 0x40, 0x53, 0x55, 0x56, 0x57, 0xB8, 0x98, 0x00, 0x02, 0x00 };

			return !memcmp(reinterpret_cast<const void*>(Addr(senderRva)), senderBytes, sizeof(senderBytes)) &&
				!memcmp(reinterpret_cast<const void*>(Addr(serializeRva)), serializerBytes, sizeof(serializerBytes)) &&
				!memcmp(reinterpret_cast<const void*>(Addr(localXuidRva)), localBytes, sizeof(localBytes)) &&
				!memcmp(reinterpret_cast<const void*>(Addr(infoSendRva)), infoBytes, sizeof(infoBytes)) &&
				MatchesCall(Addr(senderCallRva), Addr(senderRva)) &&
				MatchesCall(Addr(lobbyStateSerializeCallRva), Addr(serializeRva)) &&
				MatchesCall(Addr(inviteSerializeCallRva), Addr(serializeRva)) &&
				MatchesCall(Addr(infoSendCallRva), Addr(infoSendRva)) &&
				MatchesCall(Addr(serializeCallRva), Addr(serializeRva));
		}

		// Every exit reports, because the dangerous failure here is a silent
		// one: if a game update moves this code the signature check declines,
		// the feature stays off and nothing else looks any different - the
		// address just starts going out in the clear again. A line in the log
		// is what makes that visible.
		void InstallHooks()
		{
			if (!bo3::supported_build())
			{
				t7::append_unlock_log("ip privacy: off (unsupported game build)");
				return;
			}
			if (!SignaturesMatch())
			{
				t7::append_unlock_log("ip privacy: off (game code moved, signatures did not match)");
				return;
			}

			struct Target { std::uintptr_t rva; LPVOID detour; LPVOID* original; };
			const Target targets[] = {
				{ senderRva,    reinterpret_cast<LPVOID>(hkLobbySendMemberInfo),   reinterpret_cast<LPVOID*>(&LobbySendMemberInfo) },
				{ serializeRva, reinterpret_cast<LPVOID>(hkCommonAddrSerialize),   reinterpret_cast<LPVOID*>(&CommonAddrSerialize) },
				{ infoSendRva,  reinterpret_cast<LPVOID>(hkLobbySendInfoResponse), reinterpret_cast<LPVOID*>(&LobbySendInfoResponse) },
			};
			constexpr std::size_t targetCount = sizeof(targets) / sizeof(targets[0]);

			// All three or none. A half-installed set would redact the address in
			// one outgoing copy and send it in the clear in another, which is
			// worse than leaving the feature off.
			for (std::size_t i = 0; i < targetCount; ++i)
			{
				if (MH_CreateHook(reinterpret_cast<LPVOID>(Addr(targets[i].rva)),
					targets[i].detour, targets[i].original) == MH_OK)
				{
					continue;
				}

				while (i-- > 0)
				{
					MH_RemoveHook(reinterpret_cast<LPVOID>(Addr(targets[i].rva)));
					*targets[i].original = nullptr;
				}
				t7::append_unlock_log("ip privacy: off (could not install the hooks)");
				return;
			}

			t7::append_unlock_log("ip privacy: on");
		}
	}
	namespace functions
	{

		// With "friends only" on, invites to or from non-friends are ignored so
		// strangers cannot 'pull' us into lobbies.
		static bool IsBlockedByFriendsOnly(__int64 xuid)
		{
			const bool blocked = Protection::IsFriendsOnly && !Protection::IsFriendByXUIDUncached(xuid);
			if (blocked)
			{
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: ignored an invite or join from a non-friend - "
					"\"Only friends can join my lobby\" is on (first this session)");
			}
			return blocked;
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
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: dropped an oversized 'error' packet (first this session)");
				return 1;
			}

			if (contains_string(legit_packets, message)) {
				return CL_ConnectionlessCMD(clientNum, from, msg);
			}

			const std::string name = t7::printable(message);
			t7::note_once("cmd:" + name, "network: dropped connectionless command '" + name +
				"' (not on the allowlist; first this session)");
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
			hooks::MaintainVMTHooks();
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
			static std::atomic<bool> noted{ false };
			t7::note_first(noted, "network: dropped a packet whose checksum does not match our lobby "
				"password - a player on another password, without the patch, or a corrupt packet "
				"(first this session)");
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
			{
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: dropped a console-command instant message (always refused; "
					"first this session)");
				return 0;
			}

			case 0x66: // join request
				// Always dropped, as ReadP2PPacket already does on the Steam
				// path. The game hands these to its own join-request handler
				// (Sep RVA 0xE71C20), not LobbyMsg_HandleIM, and a malformed one
				// crashes it, so nothing here would be safe to forward.
			{
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: dropped an instant-message join request (always refused; "
					"first this session)");
				return 0;
			}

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
			const bool match = prefix1 == ZBR_PREFIX_BYTE && prefix2 == ZBR_PREFIX_BYTE2;
			if (!match)
			{
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: dropped a lobby message without our lobby password's "
					"prefix - a player on another password, or without the patch (first this session)");
			}
			return match;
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
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: refused a lobby message with an out-of-range lobby type "
					"(first this session)");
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
				if (*val <= static_cast<unsigned __int32>(LOBBY_TYPE_LAST))
				{
					return true;
				}
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: refused a lobby message with an out-of-range lobby type "
					"(unsigned; first this session)");
				return false;
			}
			if (!Protection::I_stricmp(key, "datamask"))
			{
				if (*val == 0)
				{
					static std::atomic<bool> noted{ false };
					t7::note_first(noted, "network: refused a lobby message with a zero datamask "
						"(first this session)");
					return false;
				}
				// Low 4 bits of this state word (sign-extended); while it is
				// zero, a datamask with bit 9 set is refused.
				const __int32 state = *(__int32*)REBASE(0x1686E874) << 28 >> 28;
				if (state || !(*val & 512))
				{
					return true;
				}
				static std::atomic<bool> noted{ false };
				t7::note_first(noted, "network: refused a lobby message whose datamask has bit 9 set "
					"while the session state word is zero (first this session)");
				return false;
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
			if (!*(__int16*)REBASE(0x16293150)) // out of model paths to use
			{
				return 0;
			}
			if (strlen(path) >= 64)
			{
				return 0;
			}
			return UI_Model_AllocateNode(ancestorIndex, path, persistent);
		}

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
		// being the next object's data, not a method. Re-confirm the count
		// against a new binary.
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

	namespace
	{
		// Set while the hook is meant to be in place: from ApplyVMTHooks until
		// DestroyHooks. MaintainVMTHooks does nothing outside it, so a game
		// thread still finishing a hook during teardown cannot re-install it.
		std::atomic<bool> g_vmtActive{ false };

		// Points the lobby object whose vtable lives at `slot` (currently
		// holding `table`) at our copy. Every read goes through safe_read, so a
		// table that is half torn down fails the copy instead of faulting.
		bool hookLobbyVTable(uintptr_t** slot, uintptr_t* table)
		{
			uintptr_t copy[LobbyVTableSize];
			for (std::size_t i = 0; i < LobbyVTableSize; ++i)
			{
				if (!t7::safe_read(reinterpret_cast<std::uintptr_t>(table + i), copy[i]))
				{
					return false;
				}
			}
			copy[InstantMessageSlot] = (uintptr_t)functions::Global_InstantMessage;
			// Every lobby object is the same class, so a copy already in use by
			// an older object gets the same entries written back over it.
			std::copy_n(copy, LobbyVTableSize, g_lobbyVTableCopy);
			*slot = g_lobbyVTableCopy;
			g_lobbyVTableSlot = slot;
			g_originalLobbyVTable = table;
			return true;
		}
	}

	// Where the live lobby object keeps its vtable pointer, or nullptr if there
	// is no lobby object right now. Derived fresh every time rather than
	// trusted from last time: the object is destroyed and remade as the player
	// moves between the menu and a match.
	uintptr_t** liveLobbyVTableSlot()
	{
		std::uintptr_t object = 0;
		std::uintptr_t slot = 0;
		if (!t7::safe_read(static_cast<std::uintptr_t>(DW_LOBBY), object) || !object ||
			!t7::safe_read(object + 1384, slot))
		{
			return nullptr;
		}
		return reinterpret_cast<uintptr_t**>(slot);
	}

	// Replaces the demonware lobby vtable with a copy whose instant-message
	// handler (slot 24) drops everything.
	void ApplyVMTHooks()
	{
		// There may be no lobby object yet (injecting or reloading outside a
		// lobby); MaintainVMTHooks picks it up later.
		g_vmtActive.store(true, std::memory_order_release);
		uintptr_t** const slot = liveLobbyVTableSlot();
		uintptr_t* table = nullptr;
		if (!slot || !t7::safe_read(reinterpret_cast<std::uintptr_t>(slot), table) || !table)
		{
			return;
		}
		hookLobbyVTable(slot, table);
	}

	// The lobby object is destroyed and remade as the player moves between the
	// menu and a match, and a remade object comes with the game's own vtable,
	// so a hook applied only once at start would lapse at the first match.
	// Called from a hook on the game's UI thread; looks at most once a
	// second and re-hooks whatever object is live if it is not ours.
	void MaintainVMTHooks()
	{
		static ULONGLONG nextCheck = 0;
		const ULONGLONG now = GetTickCount64();
		if (now < nextCheck || !g_vmtActive.load(std::memory_order_acquire))
		{
			return;
		}
		nextCheck = now + 1000;

		uintptr_t** const slot = liveLobbyVTableSlot();
		uintptr_t* table = nullptr;
		if (!slot || !t7::safe_read(reinterpret_cast<std::uintptr_t>(slot), table) || !table ||
			table == g_lobbyVTableCopy)
		{
			return;
		}
		hookLobbyVTable(slot, table);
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
		ip_privacy::InstallHooks();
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
		T7_HOOK(0x1E760B0, hkLoot_BuyCrate, Loot_BuyCrate);
		T7_HOOK(0x1E77490, hkLoot_SpendVials, Loot_SpendVials);

		MH_EnableHook(MH_ALL_HOOKS);
	}

#undef T7_HOOK

	void DestroyHooks()
	{
		g_vmtActive.store(false, std::memory_order_release);
		MH_DisableHook(MH_ALL_HOOKS);

		if (g_lobbyVTableSlot && g_originalLobbyVTable)
		{
			// Put the original back only if the slot still holds OUR copy.
			// If the lobby object was freed and its memory reused, whatever
			// lives there now is almost certainly not our table pointer, so
			// this declines and the stale write - the actual hazard - does not
			// happen.
			//
			// Deliberately NOT re-walking *(DW_LOBBY)+1384 to find the live slot:
			// during teardown a non-null-but-stale pointer in that chain faults
			// (measured: a build with that guard died on hot-swap 7). Reading
			// only *g_lobbyVTableSlot, the very address about to be written,
			// cannot fault anywhere the unconditional store would not have.
			if (*g_lobbyVTableSlot == g_lobbyVTableCopy)
			{
				*g_lobbyVTableSlot = g_originalLobbyVTable;
			}
			g_lobbyVTableSlot = nullptr;
			g_originalLobbyVTable = nullptr;
		}
	}

}
