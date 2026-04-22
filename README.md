# Windrose_Coopanion

Unified production package for the Windrose overlay, chat, voice sidecar, and bootstrap runtime.

This build is the **server-side UE4SS transport** version:

- players do **not** need client-side UE4SS
- the client runs only `WindroseChatOverlay.exe`
- the dedicated server runs one UE4SS C++ mod: `WindroseChatServerCpp`
- chat transport is HTTP:
  - client overlay -> server UE4SS C++ endpoint
  - server endpoint -> client overlay feed

## Folder Layout

- `client`
  Ready-to-copy files for the normal game client.
- `dedicated-server`
  Ready-to-copy files for the dedicated server with UE4SS installed.
- `source`
  Active source snapshot for the client bootstrap, overlay, voice sidecar, and server UE4SS C++ endpoint.

## Component Map

If you need a quick answer to:

- which source builds `version.dll`
- which source builds `WindroseVoiceClient.dll`
- which source builds the chat overlay
- which source is part of the active production stack

read:

- [COMPONENTS.md](E:\Windrose_Coopanion\COMPONENTS.md)
- [source/README.md](E:\Windrose_Coopanion\source\README.md)

## Client Install

Copy:

```text
E:\Windrose_Coopanion\client\R5\Binaries\Win64\...
```

into:

```text
E:\SteamLibrary\steamapps\common\Windrose\R5\Binaries\Win64\...
```

Required client files:

- `version.dll`
- `WindroseChatOverlay.exe`
- `WRChat_Client.ini`

Client UE4SS is not required in this build.

Edit:

```text
R5\Binaries\Win64\WRChat_Client.ini
```

For local testing on the same machine:

```ini
[Client]
ServerUrl=http://127.0.0.1:8765
```

For LAN/public server:

```ini
[Client]
ServerUrl=http://SERVER_IP_OR_DNS:8765
; PlayerName=OptionalDisplayName
```

If `PlayerName` is empty, the overlay tries to resolve the active Windrose identity locally from save data and logs.

## Dedicated Server Install

This requires UE4SS installed on the dedicated server.

Copy:

```text
E:\Windrose_Coopanion\dedicated-server\R5\Binaries\Win64\...
```

into:

```text
E:\SteamLibrary\steamapps\common\Windrose Dedicated Server\R5\Binaries\Win64\...
```

Required server files:

- `ue4ss/Mods/WindroseChatServerCpp/dlls/main.dll`
- `ue4ss/Mods/WindroseChatServerCpp/WRChat_Server.ini`
- `ue4ss/Mods/WindroseChatServerCpp/WRChat_Admins.json`
- `ue4ss/Mods/WindroseChatServerCpp/WRChat_Bans.json`
- `ue4ss/Mods/WindroseChatServerCpp/WRChat_Mutes.json`
- `ue4ss/Mods/WindroseChatServerCpp/WRChat_Whitelist.json`

Then merge:

```text
dedicated-server\R5\Binaries\Win64\ue4ss\Mods\mods.txt.append.txt
```

into the server `mods.txt`.

Required server entry:

```text
WindroseChatServerCpp : 1
```

Server config:

```ini
[Server]
Port=8765
MaxMessages=200
ChatRateLimitCount=10
ChatRateLimitWindowMs=8000
ChatMinIntervalMs=500
CommandMinIntervalMs=300
```

The server endpoint listens on all interfaces:

```text
http://0.0.0.0:8765
```

Open that port in firewall/router if clients connect from another machine.

## Roles And ACL Files

Server-side moderation is driven by JSON files in:

```text
ue4ss/Mods/WindroseChatServerCpp/
```

Files:

- `WRChat_Admins.json`
- `WRChat_Bans.json`
- `WRChat_Mutes.json`
- `WRChat_Whitelist.json`
- `WRChat_Players.json`

`WRChat_Admins.json` format:

```json
{
  "admins": [],
  "moderators": []
}
```

`WRChat_Bans.json`, `WRChat_Mutes.json`, and `WRChat_Whitelist.json` format:

```json
{
  "accounts": []
}
```

If the whitelist file is empty, whitelist enforcement is disabled.

Role model:

- `admin`
- `moderator`
- `player`

Hierarchy is enforced. Lower roles cannot moderate equal or higher roles.

## Controls

Client overlay controls:

- `Enter`
  Open chat input.
- `Enter` again
  Send the current message.
- `Tab` / `Shift+Tab`
  Switch chat tabs while input is open.
- `Esc`
  Cancel input.
- `Shift` / `CapsLock`
  Uppercase letters while typing.
- `Mouse wheel`
  Scroll chat history while input is open. The input view renders up to the last 10 chat lines at once.
- `PageUp` / `PageDown`
  Scroll chat history while input is open.
- `Up` / `Down`
  Step through older or newer chat lines while input is open.
- `Home` / `End`
  Jump to older or newest chat lines.

Tabs:

- `Global`
  Public chat plus notifications.
- `Notifications`
  System notifications only.
- `Commands`
  Private command replies and admin/control output, visible only to the player who ran the command.

## Server API

The UE4SS C++ server mod exposes:

```text
GET /health
GET /v1/chat/access?accountId=<id>&sessionId=<session>
GET /v1/chat/feed?since=<lastId>&accountId=<id>&sessionId=<session>
GET /v1/chat/send?speaker=<name>&message=<text>&accountId=<id>&playerId=<id>&sessionId=<session>
```

The feed format is plain text:

```text
id<TAB>unixTimestamp<TAB>speaker<TAB>message
```

## Chat Commands

Player commands:

- `/help`
- `/ping`
- `/who`
- `/players`
- `/status`

Moderator commands:

- `/say <message>`
- `/mute <player|accountId>`
- `/unmute <player|accountId>`
- `/mutes`

Admin commands:

- `/admins`
- `/bans`
- `/ban <player|accountId>`
- `/unban <player|accountId>`
- `/kick <player|accountId>`
- `/whois <player|accountId>`
- `/seen <player|accountId>`
- `/players full`
- `/reloadacl`
- `/reloadconfig`
- `/whitelist add <player|accountId>`
- `/whitelist remove <player|accountId>`
- `/whitelist list`
- `/whitelist show`

## ACL And Admin JSON Files

Server-side ACL files live here:

```text
R5\Binaries\Win64\ue4ss\Mods\WindroseChatServerCpp\
```

Files:

- `WRChat_Admins.json`
- `WRChat_Bans.json`
- `WRChat_Mutes.json`
- `WRChat_Whitelist.json`

Use `AccountId`, not SteamID and not player name.

Expected ID format:

```text
0123456789ABCDEF0123456789ABCDEF
```

That is a 32-character uppercase hex Windrose account id.

Where to find it:

- in the dedicated server log, on lines like:

```text
Name 'PLAYER_NAME'. AccountId '0123456789ABCDEF0123456789ABCDEF'
```

- in chat/admin logs when a player already used the mod

Examples:

`WRChat_Admins.json`

```json
{
  "_comment": "Use Windrose AccountId values here, not SteamID and not player name.",
  "admins": [
    "YOUR_ACCOUNT_ID_HERE"
  ],
  "moderators": []
}
```

`WRChat_Bans.json`, `WRChat_Mutes.json`, `WRChat_Whitelist.json`

```json
{
  "_comment": "Use Windrose AccountId values here, not SteamID and not player name.",
  "accounts": [
    "YOUR_ACCOUNT_ID_HERE"
  ]
}
```

Notes:

- `admins`, `moderators` are role lists
- `accounts` is the target list for ban/mute/whitelist files
- `WRChat_Players.json` is an auto-generated known players registry
- legacy `owners` entries from older builds are treated as `admins`
- current persistent data is:
  - chat logs
  - admin audit log
  - ACL JSON files
  - `WRChat_Players.json`
  - live player/session cache in memory while the server is running

Example `WRChat_Players.json`

```json
{
  "_comment": "Auto-generated known players list. Use Windrose AccountId values here, not SteamID.",
  "players": [
    {
      "accountId": "0123456789ABCDEF0123456789ABCDEF",
      "name": "PLAYER_NAME",
      "playerId": "0123456789ABCDEF0123456789ABCDEF",
      "lastSessionId": "0123456789ABCDEF0123456789ABCDEF",
      "firstSeenUnix": 1776784961,
      "lastSeenUnix": 1776784961,
      "seenCount": 1
    }
  ]
}
```

Command replies are private to the caller.

## Moderation Scope

This build now includes persistent server-side chat/admin ACLs and audit logging.

Current moderation scope is the chat/admin control plane:

- chat send/feed/access can be allowed or denied
- bans, mutes, and whitelist survive restarts
- admin actions are written to `WindroseChatAdmin.log`

This does **not** yet force a hard in-game kick or game-level account ban. That needs deeper server hooks than the current chat module exposes.

## Current Limitations

- The server now validates the active `AccountId + BLPlayerSessionId` pair from the live game session before accepting chat traffic.
- This is session-bound verification, not a standalone public auth service.
- If your hosting only allows `Content\Paks\~mods` and does not support UE4SS or extra executables, this server-side endpoint cannot run there.

## Logs

Client log:

```text
R5/Binaries/Win64/WindroseChatOverlayExternal.log
```

Server logs:

```text
R5/Binaries/Win64/ue4ss/Mods/WindroseChatServerCpp/dlls/WindroseChatServerCpp.log
R5/Binaries/Win64/ue4ss/Mods/WindroseChatServerCpp/WindroseChatServer.log
R5/Binaries/Win64/ue4ss/Mods/WindroseChatServerCpp/WindroseChatAdmin.log
```
