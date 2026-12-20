#pragma once

#include "CoreMinimal.h"

namespace MotionTrailSmoothing
{
	enum class ESolveMode
	{
		Translation,
		Rotation
	};

	// Produces a world-space control transform. Rotation preserves the offset's radius;
	// an unreachable target is projected onto that sphere. A zero offset is not
	// meaningful for rotation and is rejected.
	bool SolvePoint(const FTransform& Original, const FVector& LocalOffset,
		const FVector& Target, ESolveMode Mode, FTransform& OutTransform);
}
