# Safety Invariants & Runtime Coexistence (`SPT_Butter`)

`SPT_Butter` is engineered with strict subsystem boundaries so EFT gameplay, ballistics, quests, custom AI layers, and server/client synchronization remain unaltered.

---

## Core Design Invariants

| Domain | Behavior & Guarantee |
|---|---|
| **AI Brain & Custom Layer Neutrality** | Preserves `StandartBotBrain`, `AICoreController`, `AICoreStrategy`, `BotOwner` properties, and `BotsController.UpdateByUnity` dispatch order. Off-frustum culling never destroys or detaches active bot controllers, keeping custom brain extensions and AI task schedulers functioning normally. |
| **AI Perception & Combat Reaction** | Keeps `EnemyPartVision` linecasts and CQB responsiveness intact with automatic **0-frame wakeup** upon entering sight (`MainCamera ∪ OpticCamera`), close-quarters radius, or active combat states. |
| **Ballistics & Local Player Physics** | `LocalPlayer` animations, weapon arms, and `PreShotSyncGuard` physics transform syncs always run at **100% full rate with zero frame delay** — hit registration and recoil/movement feel are untouched. |
| **Picture-in-Picture (`OpticCamera`) Fidelity** | Any AI inside an active scoped `OpticCamera` frustum runs at full `100%` animation/pose rate regardless of distance (`0–1000 m`), eliminating distant scoped animation stepping. |
| **Headless / `-batchmode` Safety** | Automatically bypasses camera, rendering, and `MainCamera`-dependent hooks when running in headless or offscreen server environments without valid cameras. |
| **Physics Simulation Exemptions** | `PhysicsSimOpt` throttles only non-critical decorative rigidbodies while exempting vehicles, airdrops, tripwires, doors, and freshly activated objects. |
| **Fail-Closed Prologue Checks** | Every native hook verifies exact target machine-code bytes before installation. If an EFT update or another native plugin has altered those entrypoints, conflicting hooks cleanly skip themselves and log an `[UpgradeCheck]` diagnostic instead of corrupting execution. |
