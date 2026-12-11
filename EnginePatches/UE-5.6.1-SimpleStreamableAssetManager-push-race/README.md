# UE 5.6.1: use-after-free in FSimpleStreamableAssetManager (heap corruption under heavy streaming)

Applies when `s.StreamableAssets.UseSimpleStreamableAssetManager=1` (City Sample sets it; FastGeo geometry needs it for
texture streaming).

## The bug

`TLocklessGrowingStorage<T>::Push` loads the current shard pointer and then reserves a slot in it.
`ExtractShards` (called from `FSimpleStreamableAssetManager::Process`) swaps the shard pointer out and calls
`WaitForWrites`, which only waits for writers that have already reserved a slot. A writer that loaded the pointer but
has not reserved yet is invisible: the shard is processed and deleted, and the writer then runs `Reserve`, `Store` and
`Release` on freed memory. The same applies to a full shard parked in `LockedStorage`.

Symptom: a crash inside mimalloc on a later allocation, usually reading address `0x0000000100000001`. That value is
`ReservedIndex = 1, ReleasedIndex = 1` written over the free-list pointer of the freed shard block. Seen in ASSMAN
during fast traversal, with worker threads registering primitives
(`UFastGeoContainer::OnCreateRenderState_Concurrent` -> `FScene::AddPrimitive` ->
`FSimpleStreamableAssetManager::Register` -> `Push` -> `new FStorageShard`). The registration written to the freed
shard is also lost.

## The fix

`Push` counts itself in an atomic writer counter before it reads the shard pointer; `ExtractShards` waits for that
counter to reach zero after swapping the pointer out. Every writer that can still hold an extracted shard is therefore
finished before the shard reaches the consumer. The counter is a static member, so the class layout is unchanged and
only the Engine module needs rebuilding.

## Apply to Epic's installed Linux build

```bash
cd "$UE_ROOT"
patch -p1 < UE-5.6.1-SimpleStreamableAssetManager-push-race.patch
# Engine.Build.cs: add `bUsePrecompiled = false;` to the constructor
mv Engine/Build/InstalledBuild.txt Engine/Build/InstalledBuild.txt.bak
Engine/Build/BatchFiles/Linux/Build.sh UnrealEditor Linux Development -Module=Engine \
  -ForceRulesCompile -NoUBTMakefiles -UsePrecompiled
mv Engine/Build/InstalledBuild.txt.bak Engine/Build/InstalledBuild.txt
```

Back up `libUnrealEditor-Engine.so` (+ `.debug`, `.sym`), the header and `Engine.Build.cs` first; restoring them
reverts the patch.
