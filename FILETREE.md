# Project tree

```text
fsr4-unreal-linux/
├── .gitignore                         Generated output exclusions and signed SDK binary allowlist
├── AUDIT.md                           AMD source, SDK, Vulkan RHI and upstream feasibility audit
├── FILETREE.md                        Project tree
├── README.md                          Dependencies, build, launch and packaging instructions
├── SESSION.md                         Current milestone, evidence and next work
├── Config/
│   └── DefaultEngine.ini              Vulkan SM6, test map/mode and FSR defaults
├── FsrVulkanTest.uproject              Independent test project and plugin selection
├── fsr-gjtbub/                        Local upload handoff, excluded from the working repo
│   ├── source/                        Clean GitHub source copy and documentation
│   └── FSR-4.1.2-UE5.6.1-Linux-x86_64.zip  Installable GitHub Release asset
├── Native/
│   ├── CMakeLists.txt                 Builds the Vulkan feature layer
│   ├── VkLayer_FFX_fsr4_features.json Vulkan layer registration
│   ├── ffx-vk-linux-rdna4.patch       FP8 interoperability and standalone test changes
│   ├── fsr4_features.cpp              Vulkan device feature negotiation and verification
│   ├── prepare.sh                    Checks both SDK DLLs and builds the pinned bridge and layer
│   ├── package-plugin.sh             Builds, checks, and zips the Linux release asset
│   └── run-with-fsr4.sh               Compatibility entry point for older launch commands
├── Plugins/FSR/
│   ├── FSR.uplugin                    Linux temporal-only module manifest
│   ├── README.md                      Install and launch the standalone plugin
│   ├── LICENSE.txt                    AMD Unreal plugin MIT notice
│   ├── THIRD-PARTY-NOTICES.md          Redistributed components and license exceptions
│   ├── AMD-SDK-3RDPARTY.md             Unmodified upstream SDK third-party notice
│   ├── SDK-SHA256SUMS                  Original signed loader and upscaler checksums
│   ├── ffx-vk-linux.LICENSE           Upstream bridge MIT notice
│   ├── Binaries/ThirdParty/Linux/
│   │   ├── amd_fidelityfx_loader_vk.dll    Original signed SDK 2.4 Vulkan loader
│   │   └── amd_fidelityfx_upscaler_vk.dll  Original signed SDK 2.4 Vulkan upscaler
│   ├── Config/FilterPlugin.ini       Allowlisted runtime files, notices and launcher for packaged plugin
│   ├── Resources/Icon128.png          AMD plugin icon
│   ├── Tools/run-with-fsr4.sh          Compatibility entry point for older launch commands
│   ├── Shaders/Private/
│   │   ├── PostProcessFFX_FSRConvertVelocity.usf     Converts UE motion and copies reverse-Z depth
│   │   ├── PostProcessFFX_FSRCopyExposure.usf        Copies UE eye adaptation to a scalar texture
│   │   ├── PostProcessFFX_FSRCreateReactiveMask.usf  AMD optional mask generation
│   │   └── PostProcessFFX_FSRDeDither.usf            AMD scene-color preprocessing
│   └── Source/
│       ├── FFXShared/                  AMD shared API, engine compatibility headers and backend interface
│       ├── FFXFSRApi/                  AMD FSR SDK declaration wrapper
│       ├── FFXFSRSettings/             AMD settings UI and console variables
│       ├── FFXFSRTemporalUpscaling/    AMD renderer integration, history and input passes
│       ├── FFXVulkanBackend/
│       │   ├── FFXVulkanBackend.Build.cs          VulkanRHI dependencies and runtime staging
│       │   └── Private/FFXVulkanBackend.cpp       Provider load/pin/check, native Vulkan dispatch, timing and teardown
│       └── fidelityfx-sdk/            Imported AMD SDK API headers, shared support code and license
└── Source/
    ├── FsrVulkanTest.Target.cs         Linux game target
    ├── FsrVulkanTestEditor.Target.cs   Linux editor target
    └── FsrVulkanTest/
        ├── FsrVulkanTest.Build.cs      Test game dependencies
        ├── FsrVulkanTest.cpp           Game module registration
        ├── FsrVulkanTestMode.h         Test scene state and input declarations
        └── FsrVulkanTestMode.cpp       Animated test scene, exercise sequence and screenshot capture
```
