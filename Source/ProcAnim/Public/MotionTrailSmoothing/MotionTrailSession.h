#pragma once

#include "CoreMinimal.h"
#include "MotionTrailBrush.h"
#include "MotionTrailSolve.h"

class ISequencer;
class UControlRig;
class ULevelSequence;
class UMovieSceneControlRigParameterTrack;

namespace MotionTrailSmoothing
{
	class FSession
	{
	public:
		bool Capture(FString& Error);
		bool CaptureHelper(FString& Error);
		void ClearHelper();
		bool Apply(FString& Error);
		bool HasChanges() const;
		bool ShowNativeTrail(FString& Error);
		bool AdoptLegacyLayer(FString& Error);
		void SyncNativeTrail();
		bool HasPreview() const;
		bool HasValidSource() const;
		void ConstrainPreview();
		bool MoveOffset(const FVector& WorldDelta, int32 SampleIndex);

		FVector LocalOffset = FVector(0.0, 0.0, 0.0);
		double Radius = 20.0;
		double InnerRadius = 5.0;
		double Strength = 0.25;
		bool bLoop = false;
		double TrailThickness = 2.0;
		bool bShowSpeedHeatmap = false;
		bool bShowFrameMarkers = false;
		ESolveMode SolveMode = ESolveMode::Rotation;

		TArray<FPoint> Points;
		TArray<FPoint> OriginalPoints;
		TArray<FTransform> Transforms;
		TArray<FTransform> HelperTransforms;
		TArray<FFrameNumber> Frames;
		TWeakObjectPtr<ULevelSequence> Sequence;
		TWeakObjectPtr<UControlRig> Rig;
		TWeakObjectPtr<UMovieSceneControlRigParameterTrack> Track;
		TWeakPtr<ISequencer> Sequencer;
		FName ControlName;
		FName HelperName;
		FVector CapturedOffset = FVector::ZeroVector;
		TRange<FFrameNumber> CapturedRange = TRange<FFrameNumber>::Empty();
		FFrameRate CapturedDisplayRate;
		FFrameRate CapturedTickRate;
		FString StrokeStatus;
		FGuid NativeTrailId;
		bool bNeedsRecapture = false;
		bool bApplying = false;
	};
}
