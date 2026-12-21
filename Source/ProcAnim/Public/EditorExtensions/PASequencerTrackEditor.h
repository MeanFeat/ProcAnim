#pragma once

#include "ISequencerModule.h"
#include "ISequencerSection.h"
#include "Modules/ModuleManager.h"
#include "MovieSceneTrackEditor.h"

template<typename TrackType, typename SectionInterfaceType = FSequencerSection>
class TPASequencerTrackEditor : public FMovieSceneTrackEditor
{
public:
	explicit TPASequencerTrackEditor(TSharedRef<ISequencer> InSequencer)
		: FMovieSceneTrackEditor(InSequencer)
	{
	}

	virtual bool SupportsType(TSubclassOf<UMovieSceneTrack> TrackClass) const override
	{
		return TrackClass == TrackType::StaticClass();
	}

	virtual TSharedRef<ISequencerSection> MakeSectionInterface(
		UMovieSceneSection& SectionObject, UMovieSceneTrack& Track, FGuid ObjectBinding) override
	{
		return MakeShared<SectionInterfaceType>(SectionObject);
	}
};

template<typename TrackEditorType>
FDelegateHandle PARegisterSequencerTrackEditor()
{
	ISequencerModule& SequencerModule = FModuleManager::LoadModuleChecked<ISequencerModule>("Sequencer");
	return SequencerModule.RegisterTrackEditor(FOnCreateTrackEditor::CreateLambda(
		[](TSharedRef<ISequencer> Sequencer) -> TSharedRef<ISequencerTrackEditor>
		{
			return MakeShared<TrackEditorType>(Sequencer);
		}));
}

inline void PAUnregisterSequencerTrackEditor(FDelegateHandle& Handle)
{
	if (Handle.IsValid())
	{
		if (ISequencerModule* SequencerModule = FModuleManager::GetModulePtr<ISequencerModule>("Sequencer"))
		{
			SequencerModule->UnRegisterTrackEditor(Handle);
		}
		Handle.Reset();
	}
}
