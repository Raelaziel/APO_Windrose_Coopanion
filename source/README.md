# Source Layout

Quick map of the active folders in `source/`.

## Active

- `WindroseChatBootstrap`
  - builds `version.dll`
  - client bootstrap / proxy layer

- `WindroseChatExternalOverlay`
  - builds `WindroseChatOverlay.exe`
  - chat overlay UI

- `WindroseVoiceClient`
  - builds `WindroseVoiceClient.dll`
  - client-side DLL for native voice work

- `WindroseChatServerCpp`
  - builds server `main.dll`
  - HTTP chat feed, moderation, and control plane

## Archived

Legacy folders were removed from the active tree after backup. Only the components used by the current client, server, and the voice branch remain in `source/`.

For the full runtime and binary map, read:

- `../COMPONENTS.md`
