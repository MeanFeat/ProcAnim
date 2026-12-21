#include "EditorExtensions/PASequencerTrack.h"

bool UPASequencerTrack::SupportsType(TSubclassOf<UMovieSceneSection> SectionClass) const
{
	const UClass* SupportedClass = GetSectionClass().Get();
	return SupportedClass && SectionClass && SectionClass->IsChildOf(SupportedClass);
}

UMovieSceneSection* UPASequencerTrack::CreateNewSection()
{
	const TSubclassOf<UMovieSceneSection> SectionClass = GetSectionClass();
	return SectionClass && !SectionClass->HasAnyClassFlags(CLASS_Abstract)
		? NewObject<UMovieSceneSection>(this, SectionClass, NAME_None, RF_Transactional)
		: nullptr;
}

void UPASequencerTrack::AddSection(UMovieSceneSection& Section)
{
	if (SupportsType(Section.GetClass()))
	{
		Sections.AddUnique(&Section);
	}
}

const TArray<UMovieSceneSection*>& UPASequencerTrack::GetAllSections() const
{
	return Sections;
}

bool UPASequencerTrack::HasSection(const UMovieSceneSection& Section) const
{
	return Sections.Contains(&Section);
}

bool UPASequencerTrack::IsEmpty() const
{
	return Sections.IsEmpty();
}

void UPASequencerTrack::RemoveSection(UMovieSceneSection& Section)
{
	Sections.Remove(&Section);
}

void UPASequencerTrack::RemoveSectionAt(int32 SectionIndex)
{
	if (Sections.IsValidIndex(SectionIndex))
	{
		Sections.RemoveAt(SectionIndex);
	}
}

void UPASequencerTrack::RemoveAllAnimationData()
{
	Sections.Empty();
}
