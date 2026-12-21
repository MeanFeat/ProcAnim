# ProcAnim

## Prototyping Sequencer tracks

`EditorExtensions/PASequencerTrack.h` provides abstract section and nameable
track bases. Derive a section from `UPASequencerSection` (or use another
`UMovieSceneSection`), derive a track from `UPASequencerTrack`, and override
`GetSectionClass()` to return the concrete section's `StaticClass()`. The
track owns the usual serialized section list; override its virtual methods if
different section or row behavior is needed.

In an editor module, derive an editor from
`TPASequencerTrackEditor<UMyTrack>` in
`EditorExtensions/PASequencerTrackEditor.h`. Optionally supply a second
template argument derived from `FSequencerSection` and constructible from
`UMovieSceneSection&`. Override the editor's menu and section methods as
needed. Register the editor at module startup and unregister it at shutdown:

```cpp
TrackEditorHandle = PARegisterSequencerTrackEditor<FMyTrackEditor>();
// In ShutdownModule:
PAUnregisterSequencerTrackEditor(TrackEditorHandle);
```

The handle is an `FDelegateHandle` owned by the registering module. These
bases do not add a track menu entry or implement evaluation, channels,
binding policy, or a section range; implement those for the specific track.
