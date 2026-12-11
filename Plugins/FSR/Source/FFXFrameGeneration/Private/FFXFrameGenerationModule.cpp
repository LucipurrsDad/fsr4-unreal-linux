#include "FFXSharedBackend.h"
#include "Modules/ModuleManager.h"

class FFXFrameGenerationModule final : public IModuleInterface
{
	void StartupModule() override
	{
#if PLATFORM_LINUX
		if (auto* Backend = FModuleManager::GetModulePtr<IFFXSharedBackendModule>(TEXT("FFXVulkanBackend")))
		{
			Backend->GetBackend()->InstallFrameGeneration();
		}
#endif
	}
};

IMPLEMENT_MODULE(FFXFrameGenerationModule, FFXFrameGeneration)
