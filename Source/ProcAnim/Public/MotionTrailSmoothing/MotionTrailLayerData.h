#pragma once

#include "Engine/AssetUserData.h"
#include "MotionTrailLayerData.generated.h"

class UAnimLayer;
class UMovieSceneSection;

UCLASS()
class UMotionTrailLayerData : public UAssetUserData
{
	GENERATED_BODY()

public:
	virtual bool IsEditorOnly() const override { return true; }

	UPROPERTY()
	TObjectPtr<UAnimLayer> Layer;

	UPROPERTY()
	TArray<TObjectPtr<UMovieSceneSection>> Sections;
};
