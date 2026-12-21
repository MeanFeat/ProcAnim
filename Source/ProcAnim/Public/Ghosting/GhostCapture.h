#pragma once

class AStaticMeshActor;
class FName;
class FText;
class USkeletalMeshComponent;

namespace Ghosting
{
	void Capture();
	AStaticMeshActor* CaptureMesh(USkeletalMeshComponent* Source, FName FrameTag, FText& Error);
}
