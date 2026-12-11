# UE 5.6.1: data race in the RigLogic DNA reader's lazily built tables

`dna::ReaderImpl` (RigLogicLib, `Private/dna/ReaderImpl.h`) fills six tables in `DenormalizedData` the first time a
`const` getter asks for them, with no synchronisation, and the populate functions publish the table as present
(`setLODCount`) before filling it. One reader is shared by every character that uses the same face mesh, and
`FRigUnit_RigLogic_Data::MapMorphTargets` calls `GetMeshBlendShapeChannelMappingIndicesForLOD` during each instance's
first evaluation on an animation worker thread. Two instances starting in the same frame race:

    Assertion failed: ArrayNum >= 0 [ArrayView.h:253]
    FDNAReader<dna::BinaryStreamReader>::GetMeshBlendShapeChannelMappingIndicesForLOD
    FRigUnit_RigLogic_Data::MapMorphTargets          [RigUnit_RigLogic.cpp:299]
    FRigUnit_RigLogic_Data::InitializeRigLogic       [RigUnit_RigLogic.cpp:129]
    ... FParallelAnimationEvaluationTask

Seen once in ASSMAN (crowd of MetaHuman-style pedestrians sharing face meshes), one second after the crowd spawned.

The patch fills each table under a lock and publishes it through an atomic flag only when complete. As before, an
empty result is not remembered. `RigLogicLib.Build.cs` gets `bUsePrecompiled = false` so an installed build compiles it.

Rebuild (installed build): move `Engine/Build/InstalledBuild.txt` aside, then
`Build.sh UnrealEditor Linux Development -Module=RigLogicLib -ForceRulesCompile -NoUBTMakefiles -UsePrecompiled`, and
put the marker back. Only private headers of RigLogicLib change; no other module needs rebuilding.

Status: found by reading the source; the race itself was not reproduced on demand. Checked that the crowd's face rigs
still initialise and the game loads at the place of the crash.
