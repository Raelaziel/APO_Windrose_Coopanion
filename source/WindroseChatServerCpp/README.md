# WindroseChatServerCpp

Server-side UE4SS C++ chat endpoint for APO-AI ChatMod.

The mod starts a small HTTP server from the dedicated server process.

Endpoints:

```text
GET /health
GET /v1/chat/feed?since=<lastId>
GET /v1/chat/send?speaker=<name>&message=<text>
```

Config file:

```text
ue4ss/Mods/WindroseChatServerCpp/WRChat_Server.ini
```

Example:

```ini
[Server]
Port=8765
MaxMessages=200
ChatRateLimitCount=5
ChatRateLimitWindowMs=8000
ChatMinIntervalMs=500
CommandMinIntervalMs=300
```

Notes:

- This build does not require UE4SS on clients.
- Sender identity is validated against the active in-game AccountId + BLPlayerSessionId session.
- Bind address is all interfaces, so firewall rules matter.
