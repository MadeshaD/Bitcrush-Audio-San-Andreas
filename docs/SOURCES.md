# References

User-supplied sa-audio-output-fix-main.zip and sa-audio-runtime-main.zip reviewed.
AudioOutputFix by Rashid Mamarimov (sonochiwa), MIT: IMMDevice activation/vtable
hooking approach informed this plugin. Original notice in THIRD_PARTY_LICENSE.txt.
https://github.com/sonochiwa/sa-audio-output-fix
https://github.com/sonochiwa/sa-audio-runtime
AudioRuntime backend not incorporated. No vendor SDK/game assets bundled.

Microsoft API contract references:
https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiorenderclient-getbuffer
https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiorenderclient-releasebuffer
https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudioclient

Dsp algorithm is independent sample-and-hold with optional two cascaded one-pole
filters and amplitude quantization. It is not a PS1 SPU emulator.

## Channel lifetime in GTA San Andreas

The following local gta-reversed reference files informed the channel layout and lifetime checks.

- source/game_sa/Audio/Hardware/AEAudioChannel.h and AEAudioChannel.cpp
- source/game_sa/Audio/Hardware/AEStreamingChannel.cpp
- source/game_sa/Audio/Managers/AESoundManager.cpp
- source/game_sa/Audio/Hardware/AEStaticChannel.cpp
- source/game_sa/Audio/Hardware/AEAudioHardware.cpp
- source/game_sa/Audio/AESmoothFadeThread.cpp

The 1.0 US call targets, calling conventions, offsets and stop branches were cross-checked against two locally supplied game PE images. The implementation uses its own retirement queue. Game executables and third-party source trees are excluded from the archives.

The actual 1.0 US instruction sequence at 0x4F212C pushes zero for the radio resume stop flag. The executable takes precedence over the differing reconstruction. The timer replacement in https://github.com/CookiePLMonster/SilentPatch/blob/master/SilentPatchSA/SilentPatchSA.cpp was reviewed. This plugin leaves the audio clock at 0x4D9E80 intact.
