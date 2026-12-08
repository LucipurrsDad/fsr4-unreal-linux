// Copyright (c) 2026. SPDX-License-Identifier: MIT
#pragma once

#include "RenderGraphFwd.h"

class FViewInfo;
struct FTranslucencyViewResourcesMap;
struct ffxDispatchDescUpscale;

namespace FFXFSRDispatchAudit
{
	bool Begin(const FViewInfo& View, const ffxDispatchDescUpscale& Dispatch, uint64 Provider);
	bool CopyInputsAfterDispatch();
	int32 VulkanHandoffMode();
	void Copy(FRDGBuilder& GraphBuilder, const TCHAR* Name, FRDGTextureRef Texture);
	FRDGTextureRef Recompose(FRDGBuilder& GraphBuilder, const FViewInfo& View,
		const FTranslucencyViewResourcesMap& Resources, FRDGTextureRef Composed);
}
