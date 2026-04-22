# Windrose_Coopanion - Component Map

This file describes which source directory builds which runtime binary and what each part of the project is responsible for.

## Current Production Stack

### Client

- `client/R5/Binaries/Win64/version.dll`
  - role: bootstrap/proxy DLL
  - source: `source/WindroseChatBootstrap`
  - status: `active`
  - does:
    - proxies the system `version.dll`
    - starts `WindroseChatOverlay.exe`
    - optionally loads `WindroseVoiceClient.dll`

- `client/R5/Binaries/Win64/WindroseChatOverlay.exe`
  - role: chat overlay UI
  - source: `source/WindroseChatExternalOverlay`
  - status: `active`
  - does:
    - renders chat
    - handles input
    - handles tabs and history
    - polls the chat server over HTTP

- `client/R5/Binaries/Win64/WindroseVoiceClient.dll`
  - role: client-side voice sidecar DLL loaded by `version.dll`
  - source: `source/WindroseVoiceClient`
  - status: `active`, currently scaffold/diagnostic
  - does:
    - runs in-process with the game
    - logs whether voice-related dependencies are loaded
    - provides the base for the native voice implementation

- `client/R5/Binaries/Win64/WRChat_Client.ini`
  - role: client config
  - status: `active`
  - key entries:
    - `ServerUrl=...`
    - `VoiceClientDll=WindroseVoiceClient.dll` (optional)

### Server

- `dedicated-server/R5/Binaries/Win64/ue4ss/Mods/WindroseChatServerCpp/dlls/main.dll`
  - role: server-side chat/control-plane DLL
  - source: `source/WindroseChatServerCpp`
  - status: `active`
  - does:
    - exposes the HTTP endpoint
    - stores the chat feed
    - enforces ACL/rate limits
    - handles moderator/admin commands
    - maintains known players data

- `dedicated-server/.../WRChat_Server.ini`
  - role: server config
  - status: `active`

- `dedicated-server/.../WRChat_Admins.json`
- `dedicated-server/.../WRChat_Bans.json`
- `dedicated-server/.../WRChat_Mutes.json`
- `dedicated-server/.../WRChat_Whitelist.json`
- `dedicated-server/.../WRChat_Players.json`
  - role: ACL and persistent server-side state
  - status: `active`

## Source Tree

### Active Components

- `source/WindroseChatBootstrap`
  - build output: `version.dll`
  - used in production: `yes`
  - responsibility: client bootstrap

- `source/WindroseChatExternalOverlay`
  - build output: `WindroseChatOverlay.exe`
  - used in production: `yes`
  - responsibility: chat UI / overlay

- `source/WindroseVoiceClient`
  - build output: `WindroseVoiceClient.dll`
  - used in production: `yes`
  - responsibility: client-side native voice module

- `source/WindroseChatServerCpp`
  - build output: `main.dll`
  - used in production: `yes`
  - responsibility: server-side chat and control plane

### Archived Components

Legacy `WindroseChatCpp` and `WindroseChat` were removed from the active tree after backup. They are no longer part of the production source tree or the release package.

## Quick Answers

If the question is:

- `which source builds version.dll?`
  - `source/WindroseChatBootstrap`

- `which source builds the voice DLL?`
  - `source/WindroseVoiceClient`

- `which source builds the overlay EXE?`
  - `source/WindroseChatExternalOverlay`

- `which source builds the server chat DLL?`
  - `source/WindroseChatServerCpp`

- `where is the active client code?`
  - `source/WindroseChatBootstrap`
  - `source/WindroseChatExternalOverlay`
  - `source/WindroseVoiceClient`

## Current Runtime Flow

```text
version.dll
  -> WindroseChatOverlay.exe
  -> WindroseVoiceClient.dll

WindroseChatOverlay.exe
  -> HTTP
  -> WindroseChatServerCpp (server)
```

Planned voice flow:

```text
version.dll
  -> WindroseVoiceClient.dll
     -> native Unreal / EOS voice path
```
