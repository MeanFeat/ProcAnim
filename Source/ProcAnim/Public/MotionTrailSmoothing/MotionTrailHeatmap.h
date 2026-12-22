#pragma once

#include "MotionTrailBrush.h"

namespace MotionTrailSmoothing
{
	enum class ESpacingHeatmap : uint8
	{
		Off,
		Global,
		Neighbors,
		DotProduct
	};

	struct FSpacingHeatmap
	{
		TArray<FLinearColor> SegmentColors;
		bool bHasClosingSegment = false;
	};

	FSpacingHeatmap MakeSpacingHeatmap(const TArray<FPoint>& Points, bool bLoop, ESpacingHeatmap Mode);
}
