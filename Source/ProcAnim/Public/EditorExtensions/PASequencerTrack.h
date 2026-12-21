#pragma once

#include "MovieSceneNameableTrack.h"
#include "MovieSceneSection.h"
#include "PASequencerTrack.generated.h"

UCLASS(Abstract)
class PROCANIM_API UPASequencerSection : public UMovieSceneSection
{
	GENERATED_BODY()
};

UCLASS(Abstract)
class PROCANIM_API UPASequencerTrack : public UMovieSceneNameableTrack
{
	GENERATED_BODY()

public:
	virtual TSubclassOf<UMovieSceneSection> GetSectionClass() const { return nullptr; }

	virtual bool SupportsType(TSubclassOf<UMovieSceneSection> SectionClass) const override;
	virtual UMovieSceneSection* CreateNewSection() override;
	virtual void AddSection(UMovieSceneSection& Section) override;
	virtual const TArray<UMovieSceneSection*>& GetAllSections() const override;
	virtual bool HasSection(const UMovieSceneSection& Section) const override;
	virtual bool IsEmpty() const override;
	virtual void RemoveSection(UMovieSceneSection& Section) override;
	virtual void RemoveSectionAt(int32 SectionIndex) override;
	virtual void RemoveAllAnimationData() override;

private:
	UPROPERTY()
	TArray<TObjectPtr<UMovieSceneSection>> Sections;
};
