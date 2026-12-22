#pragma once

#include "CoreMinimal.h"
#include "MotionTrailBrush.h"
#include "MotionTrailHeatmap.h"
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
		bool BeginStroke();
		bool CommitStroke();
		bool CancelStroke();
		bool UndoStroke();
		void ResetPreview();
		void ClearStrokeHistory();
		bool Apply(FString& Error);
		bool HasChanges() const;
		bool HasActiveStroke() const;
		bool AdoptLegacyLayer(FString& Error);
		bool HasPreview() const;
		bool HasValidSource() const;
		void ConstrainPreview();
		bool MoveOffset(const FVector& WorldDelta, int32 SampleIndex);

		FVector LocalOffset = FVector(0.0, 0.0, 0.0);
		double Radius = 20.0;
		double InnerRadiusRatio = 0.25;
		double Strength = 0.25;
		EFalloffProfile Falloff = EFalloffProfile::Gaussian;
		bool bLoop = false;
		double TrailThickness = 5.0;
		ESpacingHeatmap HeatmapMode = ESpacingHeatmap::Global;
		bool bShowFrameMarkers = false;
		bool bAlwaysResample = false;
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
		bool bNeedsRecapture = false;
		bool bApplying = false;
		bool bIsTrailDirty = false;
		
	private:
		struct FStrokeSnapshot
		{
			TArray<FPoint> Points;
			TArray<FPoint> OriginalPoints;
			FVector LocalOffset = FVector::ZeroVector;
			FVector CapturedOffset = FVector::ZeroVector;
		};

		void RestoreStrokeSnapshot(FStrokeSnapshot&& Snapshot);

		TArray<FStrokeSnapshot> StrokeHistory;
		FStrokeSnapshot ActiveStroke;
		bool bHasActiveStroke = false;
		
		UControlRig* SelectedRig = nullptr;
		UMovieSceneControlRigParameterTrack* SelectedTrack = nullptr;
		FName SelectedName;
		
	};
}
