// Fill out your copyright notice in the Description page of Project Settings.

#pragma once
#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "PASettings.generated.h"

class UPACurveCollector;
class UMLNeuralNet;
/**
 * 
 */
UCLASS(config = ProcAnimSettings, DefaultConfig)
class PROCANIM_API UPASettings : public UObject
{
	GENERATED_BODY()

public:

	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;

	UPROPERTY(EditAnywhere, Config, Category = "Curve Reducer")
	TSoftObjectPtr<UMLNeuralNet> KeyDetectionNeuralNet = nullptr;
	
	UPROPERTY(EditAnywhere, Config, Category = "Curve Reducer")
	TSoftObjectPtr<UMLNeuralNet> TangentApproximationNeuralNet = nullptr;

	UPROPERTY(EditAnywhere, Config, Category = "Curve Reducer|Collector")
	TSoftObjectPtr<UPACurveCollector> PACurveCollector = nullptr;
	
	UPROPERTY(EditAnywhere, Config, Category = "Curve Reducer|Collector")
	bool VerifyCurvesOnAdd = true;

	UPROPERTY(EditAnywhere, Config, Category = "Animation Data")
	double DefaultFPS = 30.0;

	UPROPERTY(EditAnywhere, Config, Category = "Animation Authoring|Ghosting")
	float GhostCaptureOpacity = 0.5f;	
	
	UPROPERTY(EditAnywhere, Config, Category = "Animation Authoring|Ghosting")
	FLinearColor GhostCaptureColor = FLinearColor::Gray;
	
	UPROPERTY(EditAnywhere, Config, Category = "Animation Authoring|MotionTrail|HeatMap", Meta = (ClampMin = "1.0", ClampMax = "10.0"))
	double HeatMapSensitivity = 5.0;
	
	UPROPERTY(EditAnywhere, Config, Category = "Animation Authoring|MotionTrail|HeatMap", Meta = (ClampMin = "1"))
	int32 HeatMapNeighbourCount = 8;
	
	// todo: should we ust use UAnimationSettings::DefaultFrameRate?
	UPROPERTY(VisibleAnywhere, Category = "Animation Data")
	double DefaultFrameInterval = 1.0/DefaultFPS;
	
};
