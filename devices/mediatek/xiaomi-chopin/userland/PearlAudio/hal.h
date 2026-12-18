/* SPDX-License-Identifier: MIT */
/*
 * Minimal AudioServerPlugIn ABI for PearlAudio.driver.
 *
 * The iOS 16.5 SDK ships CoreAudioTypes but none of the HAL headers
 * (AudioHardwareBase.h, AudioServerPlugIn.h). The declarations below follow
 * Apple's public CoreAudio/AudioServerPlugIn.h: the driver vtable order, the
 * argument lists and the four-char codes must stay exactly as published.
 * Only what PearlAudio uses is declared.
 */
#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/CFPlugInCOM.h>
#include <CoreAudioTypes/CoreAudioTypes.h>
#include <sys/types.h>

#define PEARL_FCC(a, b, c, d) \
    (((UInt32)(a) << 24) | ((UInt32)(b) << 16) | ((UInt32)(c) << 8) | (UInt32)(d))

typedef UInt32 AudioObjectID;
typedef UInt32 AudioClassID;
typedef UInt32 AudioObjectPropertySelector;
typedef UInt32 AudioObjectPropertyScope;
typedef UInt32 AudioObjectPropertyElement;

typedef struct AudioObjectPropertyAddress {
    AudioObjectPropertySelector mSelector;
    AudioObjectPropertyScope mScope;
    AudioObjectPropertyElement mElement;
} AudioObjectPropertyAddress;

typedef struct PearlStreamRangedDescription {
    AudioStreamBasicDescription mFormat;
    AudioValueRange mSampleRateRange;
} PearlStreamRangedDescription;

typedef struct AudioServerPlugInClientInfo {
    UInt32 mClientID;
    pid_t mProcessID;
    Boolean mIsNativeEndian;
    CFStringRef mBundleID;
} AudioServerPlugInClientInfo;

/* Passed through only; PearlAudio never reads it. */
typedef struct AudioServerPlugInIOCycleInfo AudioServerPlugInIOCycleInfo;
typedef struct AudioServerPlugInHostInterface AudioServerPlugInHostInterface;
typedef const AudioServerPlugInHostInterface *AudioServerPlugInHostRef;

struct AudioServerPlugInHostInterface {
    OSStatus (*PropertiesChanged)(AudioServerPlugInHostRef, AudioObjectID, UInt32,
                                  const AudioObjectPropertyAddress *);
    OSStatus (*CopyFromStorage)(AudioServerPlugInHostRef, CFStringRef, CFPropertyListRef *);
    OSStatus (*WriteToStorage)(AudioServerPlugInHostRef, CFStringRef, CFPropertyListRef);
    OSStatus (*DeleteFromStorage)(AudioServerPlugInHostRef, CFStringRef);
    OSStatus (*RequestDeviceConfigurationChange)(AudioServerPlugInHostRef, AudioObjectID,
                                                 UInt64, void *);
};

typedef struct AudioServerPlugInDriverInterface AudioServerPlugInDriverInterface;
typedef AudioServerPlugInDriverInterface **AudioServerPlugInDriverRef;

struct AudioServerPlugInDriverInterface {
    void *_reserved;
    HRESULT (*QueryInterface)(void *, REFIID, LPVOID *);
    ULONG (*AddRef)(void *);
    ULONG (*Release)(void *);
    OSStatus (*Initialize)(AudioServerPlugInDriverRef, AudioServerPlugInHostRef);
    OSStatus (*CreateDevice)(AudioServerPlugInDriverRef, CFDictionaryRef,
                             const AudioServerPlugInClientInfo *, AudioObjectID *);
    OSStatus (*DestroyDevice)(AudioServerPlugInDriverRef, AudioObjectID);
    OSStatus (*AddDeviceClient)(AudioServerPlugInDriverRef, AudioObjectID,
                                const AudioServerPlugInClientInfo *);
    OSStatus (*RemoveDeviceClient)(AudioServerPlugInDriverRef, AudioObjectID,
                                   const AudioServerPlugInClientInfo *);
    OSStatus (*PerformDeviceConfigurationChange)(AudioServerPlugInDriverRef,
                                                 AudioObjectID, UInt64, void *);
    OSStatus (*AbortDeviceConfigurationChange)(AudioServerPlugInDriverRef,
                                               AudioObjectID, UInt64, void *);
    Boolean (*HasProperty)(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                           const AudioObjectPropertyAddress *);
    OSStatus (*IsPropertySettable)(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                   const AudioObjectPropertyAddress *, Boolean *);
    OSStatus (*GetPropertyDataSize)(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                    const AudioObjectPropertyAddress *, UInt32,
                                    const void *, UInt32 *);
    OSStatus (*GetPropertyData)(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                const AudioObjectPropertyAddress *, UInt32,
                                const void *, UInt32, UInt32 *, void *);
    OSStatus (*SetPropertyData)(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                const AudioObjectPropertyAddress *, UInt32,
                                const void *, UInt32, const void *);
    OSStatus (*StartIO)(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
    OSStatus (*StopIO)(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
    OSStatus (*GetZeroTimeStamp)(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                 Float64 *, UInt64 *, UInt64 *);
    OSStatus (*WillDoIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                  UInt32, Boolean *, Boolean *);
    OSStatus (*BeginIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                 UInt32, UInt32, const AudioServerPlugInIOCycleInfo *);
    OSStatus (*DoIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, AudioObjectID,
                              UInt32, UInt32, UInt32,
                              const AudioServerPlugInIOCycleInfo *, void *, void *);
    OSStatus (*EndIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                               UInt32, UInt32, const AudioServerPlugInIOCycleInfo *);
};

/* 443ABAB8-E7B3-491A-B985-BEB9187030DB */
#define kAudioServerPlugInTypeUUID \
    CFUUIDGetConstantUUIDWithBytes(NULL, 0x44, 0x3A, 0xBA, 0xB8, 0xE7, 0xB3, 0x49, 0x1A, \
                                   0xB9, 0x85, 0xBE, 0xB9, 0x18, 0x70, 0x30, 0xDB)
/* EEA5773D-CC43-49F1-8E00-8F96E7D23B17 */
#define kAudioServerPlugInDriverInterfaceUUID \
    CFUUIDGetConstantUUIDWithBytes(NULL, 0xEE, 0xA5, 0x77, 0x3D, 0xCC, 0x43, 0x49, 0xF1, \
                                   0x8E, 0x00, 0x8F, 0x96, 0xE7, 0xD2, 0x3B, 0x17)

enum {
    kAudioObjectUnknown = 0,
    kAudioObjectPlugInObject = 1,

    kAudioObjectClassID = PEARL_FCC('a', 'o', 'b', 'j'),
    kAudioPlugInClassID = PEARL_FCC('a', 'p', 'l', 'g'),
    kAudioDeviceClassID = PEARL_FCC('a', 'd', 'e', 'v'),
    kAudioStreamClassID = PEARL_FCC('a', 's', 't', 'r'),

    kAudioObjectPropertyScopeGlobal = PEARL_FCC('g', 'l', 'o', 'b'),
    kAudioObjectPropertyScopeInput = PEARL_FCC('i', 'n', 'p', 't'),
    kAudioObjectPropertyScopeOutput = PEARL_FCC('o', 'u', 't', 'p'),
    kAudioObjectPropertyElementMain = 0,

    kAudioObjectPropertyBaseClass = PEARL_FCC('b', 'c', 'l', 's'),
    kAudioObjectPropertyClass = PEARL_FCC('c', 'l', 'a', 's'),
    kAudioObjectPropertyOwner = PEARL_FCC('s', 't', 'd', 'v'),
    kAudioObjectPropertyName = PEARL_FCC('l', 'n', 'a', 'm'),
    kAudioObjectPropertyManufacturer = PEARL_FCC('l', 'm', 'a', 'k'),
    kAudioObjectPropertyOwnedObjects = PEARL_FCC('o', 'w', 'n', 'd'),

    kAudioPlugInPropertyDeviceList = PEARL_FCC('d', 'e', 'v', '#'),
    kAudioPlugInPropertyTranslateUIDToDevice = PEARL_FCC('u', 'i', 'd', 'd'),
    kAudioPlugInPropertyResourceBundle = PEARL_FCC('r', 's', 'r', 'c'),

    kAudioDevicePropertyDeviceUID = PEARL_FCC('u', 'i', 'd', ' '),
    kAudioDevicePropertyModelUID = PEARL_FCC('m', 'u', 'i', 'd'),
    kAudioDevicePropertyTransportType = PEARL_FCC('t', 'r', 'a', 'n'),
    kAudioDevicePropertyRelatedDevices = PEARL_FCC('a', 'k', 'i', 'n'),
    kAudioDevicePropertyClockDomain = PEARL_FCC('c', 'l', 'k', 'd'),
    kAudioDevicePropertyDeviceIsAlive = PEARL_FCC('l', 'i', 'v', 'n'),
    kAudioDevicePropertyDeviceIsRunning = PEARL_FCC('g', 'o', 'i', 'n'),
    kAudioDevicePropertyDeviceCanBeDefaultDevice = PEARL_FCC('d', 'f', 'l', 't'),
    kAudioDevicePropertyDeviceCanBeDefaultSystemDevice = PEARL_FCC('s', 'f', 'l', 't'),
    kAudioDevicePropertyLatency = PEARL_FCC('l', 't', 'n', 'c'),
    kAudioDevicePropertyStreams = PEARL_FCC('s', 't', 'm', '#'),
    kAudioObjectPropertyControlList = PEARL_FCC('c', 't', 'r', 'l'),
    kAudioDevicePropertySafetyOffset = PEARL_FCC('s', 'a', 'f', 't'),
    kAudioDevicePropertyNominalSampleRate = PEARL_FCC('n', 's', 'r', 't'),
    kAudioDevicePropertyAvailableNominalSampleRates = PEARL_FCC('n', 's', 'r', '#'),
    kAudioDevicePropertyIsHidden = PEARL_FCC('h', 'i', 'd', 'n'),
    kAudioDevicePropertyPreferredChannelsForStereo = PEARL_FCC('d', 'c', 'h', '2'),
    kAudioDevicePropertyPreferredChannelLayout = PEARL_FCC('s', 'r', 'n', 'd'),
    kAudioDevicePropertyZeroTimeStampPeriod = PEARL_FCC('r', 'i', 'n', 'g'),
    kAudioDevicePropertyClockIsStable = PEARL_FCC('c', 's', 't', 'b'),
    kAudioDevicePropertyBufferFrameSize = PEARL_FCC('f', 's', 'i', 'z'),
    kAudioDevicePropertyBufferFrameSizeRange = PEARL_FCC('f', 's', 'z', '#'),

    kAudioStreamPropertyIsActive = PEARL_FCC('s', 'a', 'c', 't'),
    kAudioStreamPropertyDirection = PEARL_FCC('s', 'd', 'i', 'r'),
    kAudioStreamPropertyTerminalType = PEARL_FCC('t', 'e', 'r', 'm'),
    kAudioStreamPropertyStartingChannel = PEARL_FCC('s', 'c', 'h', 'n'),
    kAudioStreamPropertyLatency = PEARL_FCC('l', 't', 'n', 'c'),
    kAudioStreamPropertyVirtualFormat = PEARL_FCC('s', 'f', 'm', 't'),
    kAudioStreamPropertyAvailableVirtualFormats = PEARL_FCC('s', 'f', 'm', 'a'),
    kAudioStreamPropertyPhysicalFormat = PEARL_FCC('p', 'f', 't', ' '),
    kAudioStreamPropertyAvailablePhysicalFormats = PEARL_FCC('p', 'f', 't', 'a'),

    kAudioDeviceTransportTypeBuiltIn = PEARL_FCC('b', 'l', 't', 'n'),
    kAudioPlugInPropertyBoxList = PEARL_FCC('b', 'o', 'x', '#'),
    kAudioPlugInPropertyTranslateUIDToBox = PEARL_FCC('u', 'i', 'd', 'b'),

    kAudioSelectorControlClassID = PEARL_FCC('s', 'l', 'c', 't'),
    kAudioDataSourceControlClassID = PEARL_FCC('d', 's', 'r', 'c'),
    kAudioSelectorControlPropertyCurrentItem = PEARL_FCC('s', 'c', 'c', 'i'),
    kAudioSelectorControlPropertyAvailableItems = PEARL_FCC('s', 'c', 'a', 'i'),
    kAudioSelectorControlPropertyItemName = PEARL_FCC('s', 'c', 'i', 'n'),

    kAudioLevelControlClassID = PEARL_FCC('l', 'e', 'v', 'l'),
    kAudioVolumeControlClassID = PEARL_FCC('v', 'l', 'm', 'e'),
    kAudioControlPropertyScope = PEARL_FCC('c', 's', 'c', 'p'),
    kAudioControlPropertyElement = PEARL_FCC('c', 'e', 'l', 'm'),
    kAudioLevelControlPropertyScalarValue = PEARL_FCC('l', 'c', 's', 'v'),
    kAudioLevelControlPropertyDecibelValue = PEARL_FCC('l', 'c', 'd', 'v'),
    kAudioLevelControlPropertyDecibelRange = PEARL_FCC('l', 'c', 'd', 'r'),
    kAudioLevelControlPropertyConvertScalarToDecibels = PEARL_FCC('l', 'c', 's', 'd'),
    kAudioLevelControlPropertyConvertDecibelsToScalar = PEARL_FCC('l', 'c', 'd', 's'),

    kAudioStreamTerminalTypeSpeaker = PEARL_FCC('s', 'p', 'k', 'r'),
    kAudioStreamTerminalTypeMicrophone = PEARL_FCC('m', 'i', 'c', 'r'),
    kPearlMicSourceInternal = PEARL_FCC('i', 'm', 'i', 'c'),
    kPearlChannelLabelMono = 42,

    kAudioServerPlugInIOOperationReadInput = PEARL_FCC('r', 'e', 'a', 'd'),
    kAudioServerPlugInIOOperationWriteMix = PEARL_FCC('r', 'i', 't', 'e'),

    kAudioHardwareNoError = 0,
    kAudioHardwareNotRunningError = PEARL_FCC('s', 't', 'o', 'p'),
    kAudioHardwareUnspecifiedError = PEARL_FCC('w', 'h', 'a', 't'),
    kAudioHardwareUnknownPropertyError = PEARL_FCC('w', 'h', 'o', '?'),
    kAudioHardwareBadPropertySizeError = PEARL_FCC('!', 's', 'i', 'z'),
    kAudioHardwareIllegalOperationError = PEARL_FCC('n', 'o', 'p', 'e'),
    kAudioHardwareBadObjectError = PEARL_FCC('!', 'o', 'b', 'j'),
    kAudioHardwareUnsupportedOperationError = PEARL_FCC('u', 'n', 'o', 'p'),
    kAudioDeviceUnsupportedFormatError = PEARL_FCC('!', 'd', 'a', 't'),
};
