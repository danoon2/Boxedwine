/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"

#ifdef __TEST

#include "../server/localserver.h"

// Keep test bodies and fixtures under source/test, not in production .cpp files.
// Prefer production entry points; use narrow declarations for private access.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

#include "cpu/testAdc.h"
#include "cpu/testAdd.h"
#include "cpu/testAnd.h"
#include "cpu/testAsmJit.h"
#include "cpu/testBCD.h"
#include "cpu/testBit.h"
#include "cpu/testCallRet.h"
#include "cpu/testCMov.h"
#include "cpu/testCmp.h"
#include "cpu/testCPU.h"
#include "cpu/testWasmJitBatch.h"
#if defined(BOXEDWINE_WASM_JIT) && defined(BOXEDWINE_MULTI_THREADED)
#include "cpu/testWasmJitModuleBroker.h"
#include "../emulation/cpu/wasm/wasmMemoryOrdering.h"
#endif
#include "cpu/testFPU.h"
#include "cpu/testIncDec.h"
#include "cpu/testJmp.h"
#include "cpu/testLoadSeg.h"
#include "cpu/testLoop.h"
#include "cpu/testMisc.h"
#include "cpu/testMMX.h"
#include "cpu/testMov.h"
#include "cpu/testMulDiv.h"
#include "cpu/testNegNot.h"
#include "cpu/testOr.h"
#include "cpu/testPushPop.h"
#include "cpu/testPushPopSeg.h"
#include "cpu/testSbb.h"
#include "cpu/testSegPrefix.h"
#include "cpu/testSet.h"
#include "cpu/testShift.h"
#include "cpu/testSSE.h"
#include "cpu/testString.h"
#include "cpu/testSub.h"
#include "cpu/testTest.h"
#include "cpu/testX86Binary.h"
#include "cpu/testX86Util.h"
#include "cpu/testXchg.h"
#include "cpu/testXor.h"
#include "devs/testDspAudio.h"
#include "mmu/testSelfModifying.h"
#include "opengl/testOpenGL.h"
#if defined(BOXEDWINE_JIT_X86) || defined(BOXEDWINE_JIT_X64) || defined(BOXEDWINE_JIT_ARMV8)
void testWasmJitFpuCache();
void testWasmJitFpuMemory();
void testWasmJitFpuIntegerStores();
void testNativeJitFpuCachePressure();
void testWasmJitFpuDivRoundFaults();
void testWasmJitFpuFaultState();
#endif

void testWaitPid();
void testX11ConcurrentInitialization();
void testX11ImageIncludeInferiors();
void testX11ClearArea();
void testX11MapBackground();
void testX11ImageScanlinePadding();
void testX11GetImageBounds();
void testX11MonochromeCopy();
void testX11ImageReadback();
void testX11PalettedDrawing();
void testX11PatternFills();
void testX11ImageRasterOperations();
void testX11PaletteInvalidation();
void testX11HiddenWindowInvalidation();
void testX11DialogFocusRevert();
void testX11DisplayWindowCleanup();
void testX11WindowAttributes();
void testX11QueryTree();
void testX11ConfigureStacking();
void testX11PointerGrabOwnership();
void testX11CursorLifetime();
void testXInputValuatorLayout();
void testCapturedMouseSensitivity();
void testX11RelativeMouseCoordinates();
void testX11RaisedTransientWindow();
#if defined(BOXEDWINE_OPENGL_SDL) && defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
void testSDLGlWindowRemovalLockOrder();
void testSDLGlWindowCreationFailure();
void testSDLGlConcurrentInitialization();
void testSDLGlThreadExitReleasesBinding();
#endif
void testWaitPidPublicationLockOrder();
void testProcessSignalWakesSigwaitMask();
void testSigsuspendRestoresMaskAndReturnsEintr();
void testSignalMaskInheritanceAndExec();
void testBlockedThreadSignalStartsHandler();
void testBlockedThreadSigquitStartsHandlerImmediately();
void testMemoryThreadCleanupUsesMemoryMutex();
void testPtraceResumeCannotLoseWakeup();
void testLastThreadDeletionRetainsMemoryWrapper();
void testExitGroupPublishesStatusAfterCleanup();
void testTerminationPinsThreadDuringLookup();
void testSigsuspendWakeRetainsConditionsUnderThreadLock();
void testThreadStartPublishesHandleBeforeEntry();
void testNativeThreadAffinity();
void testCpuCountConfiguration();
void testOpenHandlePublicationLifetime();
void testResolvedFileOpenAfterUnlink();
void testCreateFileResolutionAndIdentity();
void testCreateFileWinnerInitializesMode();
void testHardLinksShareIdentityDataAndXattrs();
void testStatxEmptyPathUsesOpenFile();
void testReadOnlyCreatePreservesZipFile();
void testZipRandomAccess();
void testZipEntryTimes();
void testDiscImageLayouts();
void testIsoFilesAndDiscChanges();
void testUdfFilesAndDiscChanges();
void testUdfAllocationAndLargeFiles();
void testMalformedUdfImages();
void testUdfSessionOffsets();
void testMalformedIsoDirectories();
void testFileCacheIdentitySurvivesRenameAndHardLink();
void testHostFolderSyncUpdatesLoadedChildren();
void testHostMountPermissions();
void testSharedFileMappingGrowthKeepsPagesShared();
void testSharedFileMappingTruncateClearsResidentBytes();
void testSharedMappedWriteIsVisibleToPread();
void testMappedFileCacheLinearBlockAlignment();
void testPwriteUpdatesResidentSharedMapping();
void testExtendingPwriteAdvancesMappedFileCacheLength();
void testMappedFileMutationOperationOrdering();
void testMmapLengthReconcileOrdersWithFileMutation();
void testWritebackPreparationOrdersWithFileMutation();
void testMappedAppendDescriptorWritebackIsPositioned();
void testMappedWritebackResultSemantics();
void testMappedAppendWithoutPositionedWriteTargetFailsCleanly();
void testExactEndMsyncPersistsSharedMappedBytes();
void testPrivateMsyncDoesNotPersistCowBytes();
void testMappedCacheTeardownPersistsSharedBytes();
void testFinalMappedRetirementOrdersWithDescriptorMutation();
void testMappedWritebackPreparationAllocationFailure();
void testMappedRetirementSurvivesProcessDestruction();
void testFinalMappedRetirementIoErrorIsRetryable();
void testFinalMappedRetirementShortWriteIsRetryable();
void testFinalMappedRetirementSerializesNewRetain();
void testMmapRejectsFileOffsetOverflowBeforeReplacement();
void testMlockValidatesMappedAccessibleRange();
void testEventWriteAcceptsReadOnlySource();
void testJoystickReportReads();
void testEventReadPreservesPrivateClone();
void testMemoryCompareAcceptsReadOnlyPages();
void testMmapHintPastGuestEnd();
void testMmapFinalGuestPage();
void testMmapFragmentedAddressSpace();
void testMremapShrinkAtomic();
void testShmCloneVm();
void testMremapRangeValidation();
void testMremapAreaBoundary();
void testMremapAfterFutexWake();
void testMremapNativeMemory();
void testMremapNativePageCopy();
void testShmatAllocationFailure();
void testMremapShmShrink();
void testMremapShmAttachment();
void testShmdtPreservesReplacements();
void testMremapPreservesCallback();
void testShmatPreservesFileMapping();
void testMmapFixedPreservesCallback();
void testMremapBoxedwineAllocation();
void testShmdtPreparationFailure();
void testMremapHighAreaExhausted();
void testMremapKeepsLinearMemory();
void testLinearMemoryPoolAllocationFailure();
void testMremapLinearMemoryAllocationFailure();
void testMunmapPreservesCallback();
void testShmdtReusedAddress();
void testShmdtUnmappedOlderAttachment();
void testShmdtFullyUnmapped();
void testShmdtCloneSnapshot();
void testInitialStackLinearAlignment();
void testMmapStackEndAlignment();
void testMmapAddressSelection();
void testElfInterpreterHonorsProgramHeaderCount();
void testMsyncRejectsUnmappedFileRange();
void testMsyncFlushesRangeAcrossFixedFileOverlay();
void testMsyncValidatesArgumentsAndAcceptsAnonymousRanges();
void testMsyncSnapshotSurvivesConcurrentPrefixTrim();
void testMremapRoundsNonAlignedShrink();
void testFileBackedMremapGrowthIsRejected();
void testMprotectRejectsWriteAcrossReadOnlySharedMapping();
void testUnmapNativeMemoryRemovesOffsetReservation();
void testMappedFileOffsetPageIndexBoundary();
void testMiddleFixedOverlayRekeysRightFileMapping();
void testClonePreservesMappedLeasePieceGrouping();
void testCloneRetirementDiagnosticsAreIndependent();
void testCloneNewLeaseRehashFailureIsTransactional();
void testCloneReusedLeaseInsertionFailureIsTransactional();
void testClonePostLeaseFailureDoesNotPublishProcess();
void testCloneMemoryAndMappedSnapshotIsAtomic();
void testCloneReservationDefersFinalRetirement();
void testConcurrentMappedLeaseDetachRetiresExactlyOnce();
void testConcurrentProcessCleanupRunsOnce();
void testCloneVmFailureDoesNotDestroySourceMemory();
void testProcessPublicationIsFinal();
void testChildrenVisibilityMutexBindsOnce();
void testWindowsNoThrowCodeWriteFlushesInstructionCache();
void testMappedRecordAllocationFailureContainment();
void testBHashTableRehashFailurePreservesEntries();
void testMappedFilePageLoadRetriesAfterMutation();
void testMmapCacheAcquireDoesNotHoldMemoryLock();
void testExecutableFixedReplacementPreparationFailurePreservesState();
void testNativeHeapSmallFreeQueueFailureIsRetryable();
void testNativeHeapConcurrentAllocFree();
void testRamPageMetadataConcurrentGrowth();
void testNativeMemoryOverlappingMappings();
void testCachedPositionedReadUsesCheckedOffsetAndSeek();
void testFtruncateBackendLengthBoundaries();
void testPrivateMappedWriteDoesNotChangePread();
void testMemfdPwriteUpdatesResidentSharedMapping();
void testMemfdPwriteRejectsUnrepresentableOffset();
void testProcessVmReadvUsesRemoteFileMappingContext();
void testReadDirectoryReturnsIsDir();
void testUtimensatPreservesAccessTimeInStat();
void testFutimensPreservesAccessTimeInFstat();
void testFutimensTime64SignExtendedSecondsPreservesAccessTimeInFstat();
void testDirectoryReparseSidecarReplacedAfterRemoveAndRecreate();
void testDotDotAfterDotResolvesToParentDirectory();
void testLinuxPathResolutionSemantics();
void testUtf8NamesSurviveNativeFilesystemReload();
void testLongNativeFilePaths();
void testTrailingDotNamesCanBeUnlinked();
void testDirectorySeekCanStoreOpaquePosition();
void testInotifyReportsChildDirectoryCreate();
void testInotifyReportsChildFileCreate();
void testInotifyReportsFileRenamePair();
void testInotifyReportsRenameAtPair();
void testInotifyReportsFchmodAttrib();
void testInotifyReportsFileWriteModify();
void testInotifyReportsCrossDirectoryMoveSides();
void testInotifyReportsLinkCreate();
void testInotifyReportsUnlinkAtDelete();
void testInotifyFollowsWatchedSymlinkTarget();
void testInotifyPollReportsChildDirectoryDelete();
void testInotifyAsyncSignalsSigioOnDelete();
void testStartupArgsWineDllOverrides();
void testStartupArgsDefaultUtf8LocaleEnvironment();
void testStartupArgsLinearMemoryOption();
void testStartupArgsMouseSensitivity();
void testStartupArgsSafeMemoryOption();
void testStartupArgsAutomationAvailability();
void testStartupArgsCueBeforeFsInit();
#ifdef BOXEDWINE_LOCAL_SERVER
void testServerEncodings();
void testServerPngRoundTrip();
void testServerRequestParsing();
void testScreenCaptureComposite();
#ifdef BOXEDWINE_RECORDER
void testRecorderWindowClipping();
#endif
void testAudioCaptureMix();
void testLocalServerEndToEnd();
void testStartupArgsLocalServerOption();
#endif
void testTerminatingThreadDoesNotEnterFutexWait();
void testSharedFutexUnmappedAddressReturnsEFAULT();
void testFutexArgumentErrors();
void testMonotonicClockIgnoresWallTimeChanges();
void testFutexExpiredTimeoutsUseTheRequestedClock();
void testFutexTime64TimeoutReadsWholeTimespec();
void testFutexRealtimeDeadlineFollowsClockChanges();
void testFutexLongTimeouts();
void testFutexWakeOpUpdatesSecondWord();
void testFutexCmpRequeueChecksValue();
#ifdef BOXEDWINE_MULTI_THREADED
void testFutexWakeReleasesWaiter();
void testFutexConditionCacheOnExec();
void testFutexWakeAfterMismatchedWait();
void testFutexSysVSharedWake();
void testFutexSharedMappingWake();
void testFutexBitsetSelectsWaiters();
void testFutexWakeHandoffPreservesBitset();
void testInterruptedFutexWaitHandsOffWake();
void testFutexSynchronousSigquitDuringRegistration();
void testFutexTerminationDuringRegistration();
void testFutexTerminationAtTimeout();
void testFutexProcessSignalRegistration();
void testFutexFatalProcessSignal();
void testFutexFatalProcessSignalTgkill();
void testFutexRepeatedFatalProcessSignals();
void testFutexConsecutiveProcessSignals();
void testFutexProcessSignalTimeout();
void testFutexProcessSignalWake();
void testFutexSingleWaiterSignalWake();
void testFutexWakeHandoffExcludesLateWaiters();
void testFutexChainedWakeHandoff();
void testFutexRequeueMovesWaiters();
void testFutexWakeOpWakesBothFutexes();
void testFutexNonPositiveWakeCountsWakeOne();
void testFutexMonotonicWaitsIgnoreWallTimeChanges();
void testFutexMonotonicDeadlineWaits();
#else
void testFutexWaitInSignalHandler();
void testFutexSignalRedirect();
void testFutexSignalAfterWake();
#endif
void testFutexSignalRestart();
void testFutexCloneVmWake();
void testRealtimeSignalsQueueEachInstance();
void testStandardSignalKeepsFirstSiginfo();
void testProcessSignalWaitClearsProcessPending();
void testSignalSenderIsTheCaller();
void testSigtimedwaitTimeoutSurvivesReentry();
void testSignalsWhileWaiterHoldsOneAreQueued();
void testProcessCpuTimeKeepsExitedThreads();
void testSigqueueinfo();
void testSignalfdReadsQueuedSiginfo();
void testClockIds();
void testCpuClocks();
void testClockNanosleepFlags();
void testQueuedSelfSignalSyscalls();
#ifdef BOXEDWINE_MULTI_THREADED
void testFullSignalQueueWhileWaiting();
#endif
void testSigtimedwaitSyscalls();
void testSignalfdSelectsLayoutByCode();
void testClockSleepSignalFrame();
void testClockSleepRealtimeAdjustment();
void testUnixSocketPollOutClearsPeerCondition();
void testUnixSocketAcceptCompletesPendingConnect();
void testUnixSocketConnectAfterEarlyAccept();
void testUnixSocketConnectAfterListenerClose();
void testUnixSocketSendmsgStreamPayloadCanBeRead();
void testUnixSocketWritevInvalidSecondIovAfterZeroLengthFirstReturnsEfault();
void testUnixSocketWritevInvalidSecondIovDoesNotPartiallyWriteFirst();
void testUnixSocketPendingConnectionsOnlyReadableForListeners();
void testSoftRingBufferConcurrentWritersPreserveData();
void testPollRegistrationCanSignalParentCondition();
void testProcessCleanupReleasesDescriptorsOutsideFdLock();
void testNativeSocketSetOobInlineCanBeReadBack();
void testNativeSocketBindUnavailableAddressReturnsEaddrnotavail();
void testNativeSocketRecvmsgReceivesOobData();
void testNativeSocketConnectCompletion();
void testNativeSocketBlockingConnectDoesNotBlockPoll();
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
void stopNativeSocketsThread();
#endif
void testNativeDatagramSocketPollDoesNotReportHangup();
void testNativeDatagramRecvmsgPeekScattersOnce();
void testNativeDatagramRecvmsgScattersSingleMessage();
void testNativeDatagramRecvmsgReportsTruncation();
void testNativeStreamRecvmsgZeroIovDoesNotConsumeData();
void testGuestWritePreservesPartialProgress();

namespace {

int totalFails = 0;

const TestEntry TEST_ENTRIES[] = {
#if defined(BOXEDWINE_OPENGL_BOOTSTRAP_TEST_ONLY)
    {testEmscriptenMtOpenGLProcAddressBootstrap,
        "Test Emscripten MT OpenGL proc bootstrap before context", TEST_ENTRY_SERIAL},
#else
    // Exercise the first initialization before another X11 test initializes it.
    {testX11ConcurrentInitialization, "Test concurrent X11 initialization", TEST_ENTRY_SERIAL},
    {testDspAudioWriteMath, "Test DSP Audio Write Math"},
    {testDSoundMixer, "Test DirectSound host mixer"},
    {testFastModeSelectionHelpers, "Test fast mode selection helpers"},
#ifdef __EMSCRIPTEN__
    {testBrowserPerformanceCounter, "Test browser performance counter precision", TEST_ENTRY_SERIAL},
#endif
#ifndef BOXEDWINE_MULTI_THREADED
    {testSingleThreadSchedulerTimeSlice, "Test single-thread scheduler timed turns", TEST_ENTRY_SERIAL},
    {testSingleThreadSchedulerTimers, "Test single-thread scheduler timer deadlines", TEST_ENTRY_SERIAL},
#ifdef __EMSCRIPTEN__
    {testBrowserSchedulerFaultRecovery, "Test browser scheduler fault recovery", TEST_ENTRY_SERIAL},
#endif
#endif
#if defined(BOXEDWINE_JIT_X86) || defined(BOXEDWINE_JIT_X64) || defined(BOXEDWINE_JIT_ARMV8)
    {testWasmJitFpuCache, "Test native JIT x87 stack cache"},
    {testWasmJitFpuMemory, "Test native JIT x87 cache memory paths"},
    {testWasmJitFpuIntegerStores, "Test native JIT x87 cached integer stores"},
    {testNativeJitFpuCachePressure, "Test native JIT x87 register pressure and entry"},
    {testWasmJitFpuDivRoundFaults, "Test native JIT x87 divide/control faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuFaultState, "Test native JIT x87 cache fault state", TEST_ENTRY_SERIAL},
#endif
#ifdef BOXEDWINE_WASM_JIT
    {testWasmJitMaterializedConditions, "Test WASM JIT materialized flag conditions"},
    {testWasmJitLoopRegisterState, "Test WASM JIT loop carried registers"},
    {testWasmJitLoopRegisterFaults, "Test WASM JIT loop carried fault state"},
    {testWasmJitLoopRegisterCodeWrite, "Test WASM JIT loop carried code write state"},
    {testWasmJitForwardLoopBranches, "Test WASM JIT forward branches within loops"},
    {testWasmJitForwardBranches, "Test WASM JIT forward branches across blocks and loops"},
    {testWasmJitRepMovsdState, "Test WASM JIT REP MOVSD cached state"},
    {testWasmJitLoopReachability, "Test WASM JIT loop reachability and cleanup jumps"},
    {testWasmJitMultipleLoops, "Test WASM JIT multiple separate loops"},
    {testWasmJitConditionalSideExits, "Test WASM JIT conditional side exits"},
    {testWasmJitSseCompareConditions, "Test WASM JIT SSE compare conditions"},
    {testWasmJitFpuCache, "Test WASM JIT x87 stack cache"},
    {testWasmJitFpuMemory, "Test WASM JIT x87 cache memory paths"},
    {testWasmJitFpuIntegerStores, "Test WASM JIT x87 cached integer stores"},
    {testWasmJitFpuInt64, "Test WASM JIT x87 cached 64-bit integers"},
    {testWasmJitFpuRawInt64, "Test WASM JIT x87 inline raw integer conversion"},
    {testWasmJitFpuIntegerFaults, "Test WASM JIT x87 cached integer faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuExtended, "Test WASM JIT x87 cached extended transfers"},
    {testWasmJitFpuBcd, "Test WASM JIT x87 cached BCD transfers"},
    {testWasmJitFpuExtendedStore, "Test WASM JIT x87 inline extended stores"},
    {testWasmJitFpuExtendedStoreLoops, "Test WASM JIT x87 inline extended store loops"},
    {testWasmJitFpuBcdDecode, "Test WASM JIT x87 inline BCD decoding"},
    {testWasmJitFpuBcdStore, "Test WASM JIT x87 inline BCD stores"},
    {testWasmJitFpuBcdStoreLoops, "Test WASM JIT x87 inline BCD store loops"},
    {testWasmJitFpu80Faults, "Test WASM JIT x87 cached ten-byte faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuExamine, "Test WASM JIT x87 cached classification"},
    {testWasmJitFpuMath, "Test WASM JIT x87 register math calls"},
    {testWasmJitFpuMathSequences, "Test WASM JIT x87 math result sequences"},
    {testWasmJitFpuMathRepresentations, "Test WASM JIT x87 math result representations"},
    {testWasmJitFpuMathRepresentationLoops, "Test WASM JIT x87 math representation loops"},
    {testWasmJitFpuMathRepresentationFaults, "Test WASM JIT x87 math representation faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuMathLoops, "Test WASM JIT x87 math loops"},
    {testWasmJitFpuMathFaults, "Test WASM JIT x87 math fault state", TEST_ENTRY_SERIAL},
    {testWasmJitFpuRemainder, "Test WASM JIT x87 cached remainders"},
    {testWasmJitFpuRemainderInputs, "Test WASM JIT x87 inline remainder input classes"},
    {testWasmJitFpuRemainderConversionLoops, "Test WASM JIT x87 inline remainder conversion loops"},
    {testWasmJitFpuRemainderConversionFaults, "Test WASM JIT x87 inline remainder conversion faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuRemainderQuotientLimits, "Test WASM JIT x87 remainder quotient limits"},
    {testWasmJitFpuRemainderExtendedSpecial, "Test WASM JIT x87 extended remainder special values"},
    {testWasmJitFpuRemainderSpecialLoops, "Test WASM JIT x87 remainder special loops"},
    {testWasmJitFpuRemainderSpecialFaults, "Test WASM JIT x87 remainder special faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuRemainderExact, "Test WASM JIT x87 exact extended remainders"},
    {testWasmJitFpuRemainderExactInputs, "Test WASM JIT x87 exact remainder inputs"},
    {testWasmJitFpuRemainderExactLoops, "Test WASM JIT x87 exact remainder loops"},
    {testWasmJitFpuRemainderExactFaults, "Test WASM JIT x87 exact remainder faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuRemainderSmallQuotients, "Test WASM JIT x87 exact zero quotients"},
    {testWasmJitFpuRemainderPowerDivisors, "Test WASM JIT x87 power-of-two divisors"},
    {testWasmJitFpuRemainderPowerLoops, "Test WASM JIT x87 power-of-two remainder loops"},
    {testWasmJitFpuRemainderPowerFaults, "Test WASM JIT x87 power-of-two remainder faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuRemainderDyadic, "Test WASM JIT x87 dyadic extended remainders"},
    {testWasmJitFpuRemainderDyadicInputs, "Test WASM JIT x87 dyadic remainder boundaries"},
    {testWasmJitFpuRemainderDyadicLoops, "Test WASM JIT x87 dyadic remainder loops"},
    {testWasmJitFpuRemainderDyadicFaults, "Test WASM JIT x87 dyadic remainder faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuScaleExtract, "Test WASM JIT x87 cached scale and extraction"},
    {testWasmJitFpuExtractAll, "Test WASM JIT x87 complete inline extraction"},
    {testWasmJitFpuScaleRange, "Test WASM JIT x87 inline scaling range"},
    {testWasmJitFpuScaleNonfinite, "Test WASM JIT x87 inline nonfinite scaling"},
    {testWasmJitFpuScaleNonfiniteLoops, "Test WASM JIT x87 nonfinite scaling loops"},
    {testWasmJitFpuScaleNonfiniteFaults, "Test WASM JIT x87 nonfinite scaling faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuScaleExtendedRounding, "Test WASM JIT x87 extended scaling rounding"},
    {testWasmJitFpuScaleExtendedSpecial, "Test WASM JIT x87 extended scaling special values"},
    {testWasmJitFpuScaleExtendedLoops, "Test WASM JIT x87 extended scaling loops"},
    {testWasmJitFpuScaleExtendedFaults, "Test WASM JIT x87 extended scaling faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuExtractScaleRangeLoops, "Test WASM JIT x87 extraction and scaling range loops"},
    {testWasmJitFpuSpecialLoops, "Test WASM JIT x87 special arithmetic loops"},
    {testWasmJitFpuSpecialFaults, "Test WASM JIT x87 special arithmetic fault state", TEST_ENTRY_SERIAL},
    {testWasmJitFpuConvert, "Test WASM JIT x87 inline extended conversion"},
    {testWasmJitFpuConvertLoops, "Test WASM JIT x87 inline conversion loops"},
    {testWasmJitFpuConvertFaults, "Test WASM JIT x87 inline conversion fault state", TEST_ENTRY_SERIAL},
    {testWasmJitFpuEnvironment, "Test WASM JIT x87 cached environments"},
    {testWasmJitFpuEnvironmentLoops, "Test WASM JIT x87 cached environment loops"},
    {testWasmJitFpuEnvironmentFaults, "Test WASM JIT x87 cached environment faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuSaveRestore, "Test WASM JIT x87 full state transfers"},
    {testWasmJitFpuSaveConversion, "Test WASM JIT x87 saved double conversion"},
    {testWasmJitFpuSaveRestoreLoops, "Test WASM JIT x87 full state loops"},
    {testWasmJitFpuSaveRestoreFaults, "Test WASM JIT x87 full state faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuBoundaries, "Test WASM JIT x87 cache exit boundaries", TEST_ENTRY_SERIAL},
    {testWasmJitFpuCompare, "Test WASM JIT x87 cached comparisons and status"},
    {testWasmJitFpuRegisters, "Test WASM JIT x87 cached register and unary operations"},
    {testWasmJitFpuConditional, "Test WASM JIT x87 cached conditional operations"},
    {testWasmJitFpuDivRound, "Test WASM JIT x87 cached division and rounding"},
    {testWasmJitFpuDivRoundFaults, "Test WASM JIT x87 cached division and rounding faults", TEST_ENTRY_SERIAL},
    {testWasmJitFpuFaultState, "Test WASM JIT x87 cache fault state", TEST_ENTRY_SERIAL},
    {testWasmJitXmmCache, "Test WASM JIT XMM cache transitions"},
    {testWasmJitXmmFaultState, "Test WASM JIT XMM cache fault state", TEST_ENTRY_SERIAL},
    {testWasmJitOnlyBlockEntryIsCallable, "Test WASM JIT subblock entries and invalidation"},
    {testExecutableFixedReplacementPreparationFailurePreservesState, "Test WASM JIT fixed replacement backend preparation is transactional", TEST_ENTRY_SERIAL},
    {testWasmJitModuleMerger, "Test WASM JIT runtime module merger"},
    {testWasmJitBatchPolicy, "Test WASM JIT runtime batch policy"},
    {testWasmJitAbandonedBlockRunsInInterpreter, "Test WASM JIT abandoned block runs in the interpreter", TEST_ENTRY_SERIAL},
    {testWasmJitMappedFileRange, "Test WASM JIT mapped file range"},
    {testWasmJitColdStringStub, "Test WASM JIT cold string fallback"},
#endif
#if defined(BOXEDWINE_WASM_JIT) && defined(BOXEDWINE_MULTI_THREADED)
    {testWasmJitMtCpuHazardStateIsCold, "Test MT WASM JIT CPU hazard state layout"},
    {testWasmJitMtBoundedDispatch, "Test MT WASM JIT bounded dispatch", TEST_ENTRY_SERIAL},
    {testWasmJitMtExecDetachPreservesSharedDecodedOps, "Test MT WASM JIT exec detach preserves shared decoded ops"},
    {testWasmJitMtModuleBrokerTransport, "Test MT WASM JIT module broker transport"},
    {testWasmJitMtStandaloneModuleBroker, "Test MT WASM JIT standalone module broker"},
    {testWasmJitMtModuleCompileRetry, "Test MT WASM JIT module compilation OOM retry", TEST_ENTRY_SERIAL},
    {testWasmJitMtGroupedModuleBroker, "Test MT WASM JIT grouped module broker"},
    {testWasmJitMtRetirementScanOrdering, "Test MT WASM JIT retirement scan ordering", TEST_ENTRY_SERIAL},
    {testWasmJitMtModuleBrokerLifecycle, "Test MT WASM JIT module broker lifecycle"},
    {testWasmJitMtModuleBrokerThreadStartOwner, "Test MT WASM JIT thread-start owner"},
    {testWasmJitMtModuleBrokerPreloadSelection, "Test MT WASM JIT preload selection"},
    {testWasmJitMtModuleBrokerExecIncarnation, "Test MT WASM JIT exec incarnation"},
    {testWasmJitMtModuleBrokerPreloadDiagnostics, "Test MT WASM JIT preload diagnostics"},
    {testWasmJitMtScheduleThreadPreload, "Test MT WASM JIT scheduleThread preload"},
    {testWasmJitMtRuntimeGrouping, "Test MT WASM JIT runtime grouping"},
    {testWasmJitMtPendingLifecycle, "Test MT WASM JIT pending lifecycle and limits"},
    {testWasmJitMtGroupedOomBlock, "Test MT WASM JIT grouped OOM construction block"},
#endif
#if defined(BOXEDWINE_WASM_JIT) && !defined(BOXEDWINE_MULTI_THREADED)
    {testWasmJitStBoundedDispatch, "Test ST WASM JIT instruction budget", TEST_ENTRY_SERIAL},
    {testWasmJitRuntimeGrouping, "Test WASM JIT runtime grouping"},
    {testWasmJitPendingLifecycle, "Test WASM JIT pending lifecycle"},
    {testWasmJitTinyAnonymousPromotion, "Test WASM JIT tiny anonymous promotion"},
    {testWasmJitGroupedOomRecovery, "Test WASM JIT grouped OOM recovery"},
    {testWasmJitOomRetryAfterRelease, "Test WASM JIT OOM retry after release"},
#endif
#ifdef BOXEDWINE_WASM_JIT
    {testWasmJitIndirectCacheState, "Test WASM JIT indirect cache state"},
#endif
#ifdef BOXEDWINE_JIT_X64
    {testJitIndirectTargetProfile, "Test JIT indirect target profile"},
    {testJitIndirectTargetFlags, "Test JIT indirect target guard flags"},
#endif
    {testFlagsAcrossIndirectJitBlockBoundary, "Test flags across indirect JIT block boundary"},
#ifdef BOXEDWINE_JIT
    {testJitOverlappingDirectJumpTarget, "Test JIT overlapping direct jump target"},
    {testJitBranchTargetBoundaries, "Test JIT branch target at block end"},
#ifndef BOXEDWINE_WASM_JIT
    {testJitDirectTargetInvalidation, "Test JIT direct target invalidation"},
#ifdef BOXEDWINE_JIT_ARMV8
    {testArmJitEntryInvalidatedBeforeDispatch, "Test ARM JIT entry invalidated before dispatch"},
#endif
#endif
#if defined(BOXEDWINE_JIT_X64) || defined(BOXEDWINE_JIT_ARMV8)
    {testJitEntryCacheInvalidation, "Test JIT compiled-entry cache invalidation"},
#endif
#if defined(BOXEDWINE_OPENGL) && defined(BOXEDWINE_MULTI_THREADED) && !defined(BOXEDWINE_WASM_JIT)
    {testJitOpenGLCallStateAndInvalidation, "Test JIT OpenGL state and code invalidation", TEST_ENTRY_SERIAL},
    {testJitOpenGLCallBoundaries, "Test JIT OpenGL call boundaries", TEST_ENTRY_SERIAL},
#endif
// MT WASM test runs have no SDL main loop for the GL dispatch.
#if defined(BOXEDWINE_OPENGL) && defined(BOXEDWINE_WASM_JIT) && !defined(BOXEDWINE_MULTI_THREADED)
    {testJitOpenGLCallStateAndInvalidation, "Test JIT OpenGL state and code invalidation", TEST_ENTRY_SERIAL},
#endif
#ifdef BOXEDWINE_VULKAN
    {testVulkanDirectStackABI, "Test Vulkan direct stack ABI", TEST_ENTRY_SERIAL},
#endif
    {testJitDirectArithmeticFlags, "Test JIT direct arithmetic flags"},
    {testJitDirectIncDecFlags, "Test JIT direct INC/DEC flags"},
    {testJitDirectNegFlags, "Test JIT direct NEG flags"},
    {testJitDirectAdcSbbFlags, "Test JIT direct ADC/SBB flags"},
    {testJitDirectShiftFlags, "Test JIT direct nonzero shift flags"},
    {testJitDirectDoubleShiftFlags, "Test JIT direct nonzero double-shift flags"},
    {testJitDirectBitTestCarry, "Test JIT direct bit-test carry"},
    {testJitDirectRotateOneFlags, "Test JIT direct count-one rotate flags"},
#endif
#if defined(BOXEDWINE_JIT) && !defined(BOXEDWINE_WASM_JIT)
    {testNativeJitRunCountWraps, "Test native JIT runCount wrap"},
    {testNativeJitCooperativeScheduling, "Test native JIT cooperative scheduling", TEST_ENTRY_SERIAL},
    {testNativeAdaptiveReturnFirstCsChange, "Test native return first CS change and cached carry helper entry", TEST_ENTRY_SERIAL},
    {testNativeJitPerformancePolicy, "Test native JIT production policy defaults and overrides", TEST_ENTRY_SERIAL},
    {testNativeJitConditionalSideExits, "Test native JIT conditional side exits"},
#endif
#ifdef BOXEDWINE_JIT_X64
    {testNativeX64MemoryPolicies, "Test x64 JIT memory policies and fault state", TEST_ENTRY_SERIAL},
    {testNativeX64CarryPolicies, "Test x64 JIT carry policies and flags", TEST_ENTRY_SERIAL},
    {testNativeX64AddressPolicies, "Test x64 JIT address policies and wraparound", TEST_ENTRY_SERIAL},
    {testNativeX64FpuPolicies, "Test x64 JIT x87 stack policy and fallbacks", TEST_ENTRY_SERIAL},
#endif
#ifdef BOXEDWINE_JIT
    {testJitDecodedChainBoundary, "Test JIT decoded chain boundary", TEST_ENTRY_SERIAL},
#endif
    {testMemoryAccess32, "Test 32-bit Memory Access"},
    {testMemoryAccess16, "Test 16-bit Memory Access"},
    {testAddR8R8_0x000, "Test Add R8,R8 000"},
    {testAddE8R8_0x000, "Test Add E8,R8 000"},
    {testAddR16R16_0x001, "Test Add R16,R16 001"},
    {testAddE16R16_0x001, "Test Add E16,R16 001"},
    {testAddR32R32_0x001, "Test Add R32,R32 001"},
    {testAddE32R32_0x001, "Test Add E32,R32 001"},
    {testAddR8R8_0x002, "Test Add R8,R8 002"},
    {testAddR8E8_0x002, "Test Add R8,E8 002"},
    {testAddR16R16_0x003, "Test Add R16,R16 003"},
    {testAddR16E16_0x003, "Test Add R16,E16 003"},
    {testAddR32R32_0x003, "Test Add R32,R32 003"},
    {testAddR32E32_0x003, "Test Add R32,E32 003"},
    {testAddAlIb_0x004, "Test Add AL,Ib 004"},
    {testAddAxIw_0x005, "Test Add AX,Iw 005"},
    {testAddEaxId_0x005, "Test Add EAX,Id 005"},
    {testPushEs_0x006, "Test Push ES 006"},
    {testPushEs_0x206, "Test Push ES 206"},
    {testPopEs_0x007, "Test Pop ES 007"},
    {testPopEs_0x207, "Test Pop ES 207"},
    {testOrR8R8_0x008, "Test Or R8,R8 008"},
    {testOrE8R8_0x008, "Test Or E8,R8 008"},
    {testOrR16R16_0x009, "Test Or R16,R16 009"},
    {testOrE16R16_0x009, "Test Or E16,R16 009"},
    {testOrR32R32_0x009, "Test Or R32,R32 009"},
    {testOrE32R32_0x009, "Test Or E32,R32 009"},
    {testOrR8R8_0x00a, "Test Or R8,R8 00a"},
    {testOrR8E8_0x00a, "Test Or R8,E8 00a"},
    {testOrR16R16_0x00b, "Test Or R16,R16 00b"},
    {testOrR16E16_0x00b, "Test Or R16,E16 00b"},
    {testOrR32R32_0x00b, "Test Or R32,R32 00b"},
    {testOrR32E32_0x00b, "Test Or R32,E32 00b"},
    {testOrAlIb_0x00c, "Test Or AL,Ib 00c"},
    {testOrAxIw_0x00d, "Test Or AX,Iw 00d"},
    {testOrEaxId_0x00d, "Test Or EAX,Id 00d"},
    {testPushCs_0x00e, "Test Push CS 00e"},
    {testPushCs_0x20e, "Test Push CS 20e"},
    {testAdcR8R8_0x010, "Test Adc R8,R8 010"},
    {testAdcE8R8_0x010, "Test Adc E8,R8 010"},
    {testAdcR16R16_0x011, "Test Adc R16,R16 011"},
    {testAdcE16R16_0x011, "Test Adc E16,R16 011"},
    {testAdcR32R32_0x011, "Test Adc R32,R32 011"},
    {testAdcE32R32_0x011, "Test Adc E32,R32 011"},
    {testAdcR8R8_0x012, "Test Adc R8,R8 012"},
    {testAdcR8E8_0x012, "Test Adc R8,E8 012"},
    {testAdcR16R16_0x013, "Test Adc R16,R16 013"},
    {testAdcR16E16_0x013, "Test Adc R16,E16 013"},
    {testAdcR32R32_0x013, "Test Adc R32,R32 013"},
    {testAdcR32E32_0x013, "Test Adc R32,E32 013"},
    {testAdcAlIb_0x014, "Test Adc AL,Ib 014"},
    {testAdcAxIw_0x015, "Test Adc AX,Iw 015"},
    {testAdcEaxId_0x015, "Test Adc EAX,Id 015"},
    {testPushSs_0x016, "Test Push SS 016"},
    {testPushSs_0x216, "Test Push SS 216"},
    {testPopSs_0x017, "Test Pop SS 017"},
    {testPopSs_0x217, "Test Pop SS 217"},
    {testSbbR8R8_0x018, "Test Sbb R8,R8 018"},
    {testSbbE8R8_0x018, "Test Sbb E8,R8 018"},
    {testSbbR16R16_0x019, "Test Sbb R16,R16 019"},
    {testSbbE16R16_0x019, "Test Sbb E16,R16 019"},
    {testSbbR32R32_0x019, "Test Sbb R32,R32 019"},
    {testSbbE32R32_0x019, "Test Sbb E32,R32 019"},
    {testSbbR8R8_0x01a, "Test Sbb R8,R8 01a"},
    {testSbbR8E8_0x01a, "Test Sbb R8,E8 01a"},
    {testSbbR16R16_0x01b, "Test Sbb R16,R16 01b"},
    {testSbbR16E16_0x01b, "Test Sbb R16,E16 01b"},
    {testSbbR32R32_0x01b, "Test Sbb R32,R32 01b"},
    {testSbbR32E32_0x01b, "Test Sbb R32,E32 01b"},
    {testSbbAlIb_0x01c, "Test Sbb AL,Ib 01c"},
    {testSbbAxIw_0x01d, "Test Sbb AX,Iw 01d"},
    {testSbbEaxId_0x01d, "Test Sbb EAX,Id 01d"},
    {testPushDs_0x01e, "Test Push DS 01e"},
    {testPushDs_0x21e, "Test Push DS 21e"},
    {testPopDs_0x01f, "Test Pop DS 01f"},
    {testPopDs_0x21f, "Test Pop DS 21f"},
    {testAndR8R8_0x020, "Test And R8,R8 020"},
    {testAndE8R8_0x020, "Test And E8,R8 020"},
    {testAndR16R16_0x021, "Test And R16,R16 021"},
    {testAndE16R16_0x021, "Test And E16,R16 021"},
    {testAndR32R32_0x021, "Test And R32,R32 021"},
    {testAndE32R32_0x021, "Test And E32,R32 021"},
    {testAndR8R8_0x022, "Test And R8,R8 022"},
    {testAndR8E8_0x022, "Test And R8,E8 022"},
    {testAndR16R16_0x023, "Test And R16,R16 023"},
    {testAndR16E16_0x023, "Test And R16,E16 023"},
    {testAndR32R32_0x023, "Test And R32,R32 023"},
    {testAndR32E32_0x023, "Test And R32,E32 023"},
    {testAndAlIb_0x024, "Test And AL,Ib 024"},
    {testAndAxIw_0x025, "Test And AX,Iw 025"},
    {testAndEaxId_0x025, "Test And EAX,Id 025"},
    {testSegEs_0x026, "Test Seg ES 026"},
    {testSegEs_0x226, "Test Seg ES 226"},
    {testDaa_0x027, "Test DAA 027"},
    {testSubR8R8_0x028, "Test Sub R8,R8 028"},
    {testSubE8R8_0x028, "Test Sub E8,R8 028"},
    {testSubR16R16_0x029, "Test Sub R16,R16 029"},
    {testSubE16R16_0x029, "Test Sub E16,R16 029"},
    {testSubR32R32_0x029, "Test Sub R32,R32 029"},
    {testSubE32R32_0x029, "Test Sub E32,R32 029"},
    {testSubR8R8_0x02a, "Test Sub R8,R8 02a"},
    {testSubR8E8_0x02a, "Test Sub R8,E8 02a"},
    {testSubR16R16_0x02b, "Test Sub R16,R16 02b"},
    {testSubR16E16_0x02b, "Test Sub R16,E16 02b"},
    {testSubR32R32_0x02b, "Test Sub R32,R32 02b"},
    {testSubR32E32_0x02b, "Test Sub R32,E32 02b"},
    {testSubAlIb_0x02c, "Test Sub AL,Ib 02c"},
    {testSubAxIw_0x02d, "Test Sub AX,Iw 02d"},
    {testSubEaxId_0x02d, "Test Sub EAX,Id 02d"},
    {testSegCs_0x02e, "Test Seg CS 02e"},
    {testSegCs_0x22e, "Test Seg CS 22e"},
    {testDas_0x02f, "Test DAS 02f"},
    {testXorR8R8_0x030, "Test Xor R8,R8 030"},
    {testXorE8R8_0x030, "Test Xor E8,R8 030"},
    {testXorR16R16_0x031, "Test Xor R16,R16 031"},
    {testXorE16R16_0x031, "Test Xor E16,R16 031"},
    {testXorR32R32_0x031, "Test Xor R32,R32 031"},
    {testXorE32R32_0x031, "Test Xor E32,R32 031"},
    {testXorR8R8_0x032, "Test Xor R8,R8 032"},
    {testXorR8E8_0x032, "Test Xor R8,E8 032"},
    {testXorR16R16_0x033, "Test Xor R16,R16 033"},
    {testXorR16E16_0x033, "Test Xor R16,E16 033"},
    {testXorR32R32_0x033, "Test Xor R32,R32 033"},
    {testXorR32E32_0x033, "Test Xor R32,E32 033"},
    {testXorAlIb_0x034, "Test Xor AL,Ib 034"},
    {testXorAxIw_0x035, "Test Xor AX,Iw 035"},
    {testXorEaxId_0x035, "Test Xor EAX,Id 035"},
    {testSegSs_0x036, "Test Seg SS 036"},
    {testSegSs_0x236, "Test Seg SS 236"},
    {testAaa_0x037, "Test AAA 037"},
    {testCmpR8R8_0x038, "Test Cmp R8,R8 038"},
    {testCmpE8R8_0x038, "Test Cmp E8,R8 038"},
    {testCmpR16R16_0x039, "Test Cmp R16,R16 039"},
    {testCmpE16R16_0x039, "Test Cmp E16,R16 039"},
    {testCmpR32R32_0x039, "Test Cmp R32,R32 039"},
    {testCmpE32R32_0x039, "Test Cmp E32,R32 039"},
    {testCmpR8R8_0x03a, "Test Cmp R8,R8 03a"},
    {testCmpR8E8_0x03a, "Test Cmp R8,E8 03a"},
    {testCmpR16R16_0x03b, "Test Cmp R16,R16 03b"},
    {testCmpR16E16_0x03b, "Test Cmp R16,E16 03b"},
    {testCmpR32R32_0x03b, "Test Cmp R32,R32 03b"},
    {testCmpR32E32_0x03b, "Test Cmp R32,E32 03b"},
    {testCmpAlIb_0x03c, "Test Cmp AL,Ib 03c"},
    {testCmpAxIw_0x03d, "Test Cmp AX,Iw 03d"},
    {testCmpEaxId_0x03d, "Test Cmp EAX,Id 03d"},
    {testSegDs_0x03e, "Test Seg DS 03e"},
    {testSegDs_0x23e, "Test Seg DS 23e"},
    {testAas_0x03f, "Test AAS 03f"},
    {testIncR16_0x040, "Test Inc R16 040"},
    {testIncR32_0x240, "Test Inc R32 240"},
    {testDecR16_0x048, "Test Dec R16 048"},
    {testDecR32_0x248, "Test Dec R32 248"},
    {testPushR16_0x050, "Test Push R16 050"},
    {testPushR32_0x250, "Test Push R32 250"},
    {testPopR16_0x058, "Test Pop R16 058"},
    {testPopR32_0x258, "Test Pop R32 258"},
    {testPushA16_0x060, "Test PushA 060"},
    {testPushA32_0x260, "Test PushA 260"},
    {testPopA16_0x061, "Test PopA 061"},
    {testPopA32_0x261, "Test PopA 261"},
    {testBoundR16M16_0x062, "Test Bound R16,M16 062"},
    {testBoundR32M32_0x262, "Test Bound R32,M32 262"},
    {testSegFs_0x064, "Test Seg FS 064"},
    {testSegFs_0x264, "Test Seg FS 264"},
    {testSegGs_0x065, "Test Seg GS 065"},
    {testSegGs_0x265, "Test Seg GS 265"},
    {testOpSizePrefix_0x066, "Test Operand size prefix 066"},
    {testOpSizePrefix_0x266, "Test Operand size prefix 266"},
    {testAddressPrefix_0x067, "Test Address prefix 067"},
    {testAddressPrefix_0x267, "Test Address prefix 267"},
    {testPushIw_0x068, "Test Push Iw 068"},
    {testPushId_0x268, "Test Push Id 268"},
    {testIMulR16E16Iw_0x069, "Test IMul R16,E16,Iw 069"},
    {testIMulR32E32Id_0x269, "Test IMul R32,E32,Id 269"},
    {testPushIb16_0x06a, "Test Push Ib 06a"},
    {testPushIb32_0x26a, "Test Push Ib 26a"},
    {testIMulR16E16Ib_0x06b, "Test IMul R16,E16,Ib 06b"},
    {testIMulR32E32Ib_0x26b, "Test IMul R32,E32,Ib 26b"},
    {testJO_0x070, "Test JO 070"},
    {testJO_0x270, "Test JO 270"},
    {testJNO_0x071, "Test JNO 071"},
    {testJNO_0x271, "Test JNO 271"},
    {testJB_0x072, "Test JB 072"},
    {testJB_0x272, "Test JB 272"},
    {testJNB_0x073, "Test JNB 073"},
    {testJNB_0x273, "Test JNB 273"},
    {testJZ_0x074, "Test JZ 074"},
    {testJZ_0x274, "Test JZ 274"},
    {testJNZ_0x075, "Test JNZ 075"},
    {testJNZ_0x275, "Test JNZ 275"},
    {testJBE_0x076, "Test JBE 076"},
    {testJBE_0x276, "Test JBE 276"},
    {testJNBE_0x077, "Test JNBE 077"},
    {testJNBE_0x277, "Test JNBE 277"},
    {testJS_0x078, "Test JS 078"},
    {testJS_0x278, "Test JS 278"},
    {testJNS_0x079, "Test JNS 079"},
    {testJNS_0x279, "Test JNS 279"},
    {testJP_0x07a, "Test JP 07a"},
    {testJP_0x27a, "Test JP 27a"},
    {testJNP_0x07b, "Test JNP 07b"},
    {testJNP_0x27b, "Test JNP 27b"},
    {testJL_0x07c, "Test JL 07c"},
    {testJL_0x27c, "Test JL 27c"},
    {testJNL_0x07d, "Test JNL 07d"},
    {testJNL_0x27d, "Test JNL 27d"},
    {testJLE_0x07e, "Test JLE 07e"},
    {testJLE_0x27e, "Test JLE 27e"},
    {testJNLE_0x07f, "Test JNLE 07f"},
    {testJNLE_0x27f, "Test JNLE 27f"},
    {testAddE8Ib_0x080, "Test Add E8,Ib 080"},
    {testOrE8Ib_0x080, "Test Or E8,Ib 080"},
    {testAdcE8Ib_0x080, "Test Adc E8,Ib 080"},
    {testSbbE8Ib_0x080, "Test Sbb E8,Ib 080"},
    {testAndE8Ib_0x080, "Test And E8,Ib 080"},
    {testSubE8Ib_0x080, "Test Sub E8,Ib 080"},
    {testXorE8Ib_0x080, "Test Xor E8,Ib 080"},
    {testCmpE8Ib_0x080, "Test Cmp E8,Ib 080"},
    {testAddE8Ib_0x280, "Test Add E8,Ib 280"},
    {testOrE8Ib_0x280, "Test Or E8,Ib 280"},
    {testAdcE8Ib_0x280, "Test Adc E8,Ib 280"},
    {testSbbE8Ib_0x280, "Test Sbb E8,Ib 280"},
    {testAndE8Ib_0x280, "Test And E8,Ib 280"},
    {testSubE8Ib_0x280, "Test Sub E8,Ib 280"},
    {testXorE8Ib_0x280, "Test Xor E8,Ib 280"},
    {testCmpE8Ib_0x280, "Test Cmp E8,Ib 280"},
    {testAddE16Iw_0x081, "Test Add E16,Iw 081"},
    {testOrE16Iw_0x081, "Test Or E16,Iw 081"},
    {testAdcE16Iw_0x081, "Test Adc E16,Iw 081"},
    {testSbbE16Iw_0x081, "Test Sbb E16,Iw 081"},
    {testAndE16Iw_0x081, "Test And E16,Iw 081"},
    {testSubE16Iw_0x081, "Test Sub E16,Iw 081"},
    {testXorE16Iw_0x081, "Test Xor E16,Iw 081"},
    {testCmpE16Iw_0x081, "Test Cmp E16,Iw 081"},
    {testAddE32Id_0x281, "Test Add E32,Id 281"},
    {testOrE32Id_0x281, "Test Or E32,Id 281"},
    {testAdcE32Id_0x281, "Test Adc E32,Id 281"},
    {testSbbE32Id_0x281, "Test Sbb E32,Id 281"},
    {testAndE32Id_0x281, "Test And E32,Id 281"},
    {testSubE32Id_0x281, "Test Sub E32,Id 281"},
    {testXorE32Id_0x281, "Test Xor E32,Id 281"},
    {testCmpE32Id_0x281, "Test Cmp E32,Id 281"},
    {testAddE8Ib_0x082, "Test Add E8,Ib 082"},
    {testOrE8Ib_0x082, "Test Or E8,Ib 082"},
    {testAdcE8Ib_0x082, "Test Adc E8,Ib 082"},
    {testSbbE8Ib_0x082, "Test Sbb E8,Ib 082"},
    {testAndE8Ib_0x082, "Test And E8,Ib 082"},
    {testSubE8Ib_0x082, "Test Sub E8,Ib 082"},
    {testXorE8Ib_0x082, "Test Xor E8,Ib 082"},
    {testCmpE8Ib_0x082, "Test Cmp E8,Ib 082"},
    {testAddE8Ib_0x282, "Test Add E8,Ib 282"},
    {testOrE8Ib_0x282, "Test Or E8,Ib 282"},
    {testAdcE8Ib_0x282, "Test Adc E8,Ib 282"},
    {testSbbE8Ib_0x282, "Test Sbb E8,Ib 282"},
    {testAndE8Ib_0x282, "Test And E8,Ib 282"},
    {testSubE8Ib_0x282, "Test Sub E8,Ib 282"},
    {testXorE8Ib_0x282, "Test Xor E8,Ib 282"},
    {testCmpE8Ib_0x282, "Test Cmp E8,Ib 282"},
    {testAddE16Ib_0x083, "Test Add E16,Ib 083"},
    {testOrE16Ib_0x083, "Test Or E16,Ib 083"},
    {testAdcE16Ib_0x083, "Test Adc E16,Ib 083"},
    {testSbbE16Ib_0x083, "Test Sbb E16,Ib 083"},
    {testAndE16Ib_0x083, "Test And E16,Ib 083"},
    {testSubE16Ib_0x083, "Test Sub E16,Ib 083"},
    {testXorE16Ib_0x083, "Test Xor E16,Ib 083"},
    {testCmpE16Ib_0x083, "Test Cmp E16,Ib 083"},
    {testAddE32Ib_0x283, "Test Add E32,Ib 283"},
    {testOrE32Ib_0x283, "Test Or E32,Ib 283"},
    {testAdcE32Ib_0x283, "Test Adc E32,Ib 283"},
    {testSbbE32Ib_0x283, "Test Sbb E32,Ib 283"},
    {testAndE32Ib_0x283, "Test And E32,Ib 283"},
    {testSubE32Ib_0x283, "Test Sub E32,Ib 283"},
    {testXorE32Ib_0x283, "Test Xor E32,Ib 283"},
    {testCmpE32Ib_0x283, "Test Cmp E32,Ib 283"},
    {testTestR8R8_0x084, "Test Test R8,R8 084"},
    {testTestE8R8_0x084, "Test Test E8,R8 084"},
    {testTestR8R8_0x284, "Test Test R8,R8 284"},
    {testTestE8R8_0x284, "Test Test E8,R8 284"},
    {testTestR16R16_0x085, "Test Test R16,R16 085"},
    {testTestE16R16_0x085, "Test Test E16,R16 085"},
    {testTestR32R32_0x285, "Test Test R32,R32 285"},
    {testTestE32R32_0x285, "Test Test E32,R32 285"},
    {testXchgR8R8_0x086, "Test Xchg R8,R8 086"},
    {testXchgE8R8_0x086, "Test Xchg E8,R8 086"},
    {testXchgR8R8_0x286, "Test Xchg R8,R8 286"},
    {testXchgE8R8_0x286, "Test Xchg E8,R8 286"},
    {testXchgR16R16_0x087, "Test Xchg R16,R16 087"},
    {testXchgE16R16_0x087, "Test Xchg E16,R16 087"},
    {testXchgR32R32_0x287, "Test Xchg R32,R32 287"},
    {testXchgE32R32_0x287, "Test Xchg E32,R32 287"},
    {testMovR8R8_0x088, "Test Mov R8,R8 088"},
    {testMovE8R8_0x088, "Test Mov E8,R8 088"},
    {testMovR8R8_0x288, "Test Mov R8,R8 288"},
    {testMovE8R8_0x288, "Test Mov E8,R8 288"},
    {testMovR16R16_0x089, "Test Mov R16,R16 089"},
    {testMovE16R16_0x089, "Test Mov E16,R16 089"},
    {testMovR32R32_0x289, "Test Mov R32,R32 289"},
    {testMovE32R32_0x289, "Test Mov E32,R32 289"},
    {testMovR8R8_0x08a, "Test Mov R8,R8 08a"},
    {testMovR8E8_0x08a, "Test Mov R8,E8 08a"},
    {testMovR8R8_0x28a, "Test Mov R8,R8 28a"},
    {testMovR8E8_0x28a, "Test Mov R8,E8 28a"},
    {testMovR16R16_0x08b, "Test Mov R16,R16 08b"},
    {testMovR16E16_0x08b, "Test Mov R16,E16 08b"},
    {testMovR32R32_0x28b, "Test Mov R32,R32 28b"},
    {testMovR32E32_0x28b, "Test Mov R32,E32 28b"},
    {testMovE16Sreg_0x08c, "Test Mov E16,Sreg 08c"},
    {testMovE32Sreg_0x28c, "Test Mov E32,Sreg 28c"},
    {testLeaR16M_0x08d, "Test Lea R16,M 08d"},
    {testLeaR32M_0x28d, "Test Lea R32,M 28d"},
    {testMovSregE16_0x08e, "Test Mov Sreg,E16 08e"},
    {testMovSregE32_0x28e, "Test Mov Sreg,E32 28e"},
    {testPopE16_0x08f, "Test Pop E16 08f"},
    {testPopE32_0x28f, "Test Pop E32 28f"},
    {testXchgR16Ax_0x090, "Test Xchg AX,AX 090"},
    {testXchgR32Eax_0x290, "Test Xchg EAX,EAX 290"},
    {testXchgR16Ax_0x091, "Test Xchg CX,AX 091"},
    {testXchgR32Eax_0x291, "Test Xchg ECX,EAX 291"},
    {testXchgR16Ax_0x092, "Test Xchg DX,AX 092"},
    {testXchgR32Eax_0x292, "Test Xchg EDX,EAX 292"},
    {testXchgR16Ax_0x093, "Test Xchg BX,AX 093"},
    {testXchgR32Eax_0x293, "Test Xchg EBX,EAX 293"},
    {testXchgR16Ax_0x094, "Test Xchg SP,AX 094"},
    {testXchgR32Eax_0x294, "Test Xchg ESP,EAX 294"},
    {testXchgR16Ax_0x095, "Test Xchg BP,AX 095"},
    {testXchgR32Eax_0x295, "Test Xchg EBP,EAX 295"},
    {testXchgR16Ax_0x096, "Test Xchg SI,AX 096"},
    {testXchgR32Eax_0x296, "Test Xchg ESI,EAX 296"},
    {testXchgR16Ax_0x097, "Test Xchg DI,AX 097"},
    {testXchgR32Eax_0x297, "Test Xchg EDI,EAX 297"},
    {testCmpXchgE8R8_0x1b0, "Test CmpXchg E8,R8 1b0"},
    {testCmpXchgE8R8_0x3b0, "Test CmpXchg E8,R8 3b0"},
    {testCmpXchgE16R16_0x1b1, "Test CmpXchg E16,R16 1b1"},
    {testCmpXchgE32R32_0x3b1, "Test CmpXchg E32,R32 3b1"},
    {testJitCmpXchgBranchAfterEmulatedOp, "Test JIT cmpxchg branch after emulated op"},
    {testJitCmpXchgEmulateSync, "Test JIT cmpxchg emulate sync"},
    {testJitCmpXchgPrefixSkippedEntry, "Test JIT cmpxchg prefix-skipped entry"},
    {testCbw_0x098, "Test Cbw 098"},
    {testCwde_0x298, "Test Cwde 298"},
    {testCwd_0x099, "Test Cwd 099"},
    {testCdq_0x299, "Test Cdq 299"},
    {testPushF16_0x09c, "Test Pushf 09c"},
    {testPushF32_0x29c, "Test Pushf 29c"},
    {testCliRaisesProtectionFault, "Test Cli raises protection fault", TEST_ENTRY_SERIAL},
    {testPrefixedCliRaisesProtectionFault, "Test prefixed cli raises protection fault", TEST_ENTRY_SERIAL},
    {testOverlongPrefixedCliDoesNotPoisonCodeCache, "Test overlong prefixed cli does not poison code cache", TEST_ENTRY_SERIAL},
    {testInt2dRaisesInterruptProtectionFault, "Test int 2d raises interrupt protection fault", TEST_ENTRY_SERIAL},
    {testInt3ImmediateRaisesBreakpoint, "Test int 3 immediate raises breakpoint", TEST_ENTRY_SERIAL},
    {testInt4RaisesOverflowTrap, "Test int 4 raises overflow trap", TEST_ENTRY_SERIAL},
    {testIntoRaisesConditionalOverflowTrap, "Test into raises conditional overflow trap", TEST_ENTRY_SERIAL},
    {testIntegerDivideFaults, "Test integer divide fault metadata", TEST_ENTRY_SERIAL},
    {testBoundsExceptions, "Test bound exceptions", TEST_ENTRY_SERIAL},
    {testExceptionInstructionMetadata, "Test CPU exception instruction metadata", TEST_ENTRY_SERIAL},
    {testSegmentNotPresentExceptions, "Test absent segment exception metadata", TEST_ENTRY_SERIAL},
    {testPageFaultMetadata, "Test page fault metadata", TEST_ENTRY_SERIAL},
    {testResumeFlagSuppressesOneBreakpoint, "Test resume flag suppresses one execution breakpoint", TEST_ENTRY_SERIAL},
    {testPortIoRaisesProtectionFault, "Test port I/O raises protection fault", TEST_ENTRY_SERIAL},
    {testDescriptorTableQueries, "Test descriptor table queries"},
    {testDescriptorSelectorQueries, "Test descriptor selector queries"},
    {testHltRaisesProtectionFault, "Test hlt raises protection fault", TEST_ENTRY_SERIAL},
    {testInvalidInterruptRaisesProtectionFault, "Test invalid interrupt raises protection fault", TEST_ENTRY_SERIAL},
    {testControlRegisterAccessRaisesProtectionFault, "Test control register access raises protection fault", TEST_ENTRY_SERIAL},
    {testNullSegmentMoffsRaisesProtectionFault, "Test null segment moffs raises protection fault", TEST_ENTRY_SERIAL},
    {testPopSsFromCodeSelectorRaisesProtectionFault, "Test pop ss from code selector raises protection fault", TEST_ENTRY_SERIAL},
    {testInstructionFetchFaultSetsExecuteBit, "Test instruction fetch fault sets execute bit", TEST_ENTRY_SERIAL},
    {testSingleStepRaisesTrap, "Test single-step raises trap", TEST_ENTRY_SERIAL},
    {testSingleStepRaisesTrapAfterRet, "Test single-step raises trap after ret", TEST_ENTRY_SERIAL},
    {testIcebpRaisesSingleStepTrap, "Test icebp raises single-step trap", TEST_ENTRY_SERIAL},
    {testDivpsRaisesSimdException, "Test divps raises SIMD exception", TEST_ENTRY_SERIAL},
    {testDivssRaisesSimdException, "Test divss raises SIMD exception", TEST_ENTRY_SERIAL},
    {testSseDivFastPathDecision, "Test SSE divide fast path decision"},
    {testX87DivFastPathDecision, "Test x87 divide fast path decision"},
    {testX87ExceptionSummaryState, "Test x87 exception summary state"},
    {testX87FwaitRaisesPendingException, "Test x87 fwait raises pending exception", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_JIT_ARMV8
    {testArmJitPollExitState, "Test ARM JIT poll exit state", TEST_ENTRY_SERIAL},
#endif
    {testJitSignalPendingReset, "Test JIT signal pending reset", TEST_ENTRY_SERIAL},
    {testJitThreadTermination, "Test JIT thread termination", TEST_ENTRY_SERIAL},
    {testJitSignalPendingQueuedSignal, "Test JIT signal pending queued signal", TEST_ENTRY_SERIAL},
    {testJitSignalPendingDispatch, "Test JIT signal pending dispatch", TEST_ENTRY_SERIAL},
    {testHardwareBreakpointRaisesTrap, "Test hardware breakpoint raises trap", TEST_ENTRY_SERIAL},
    {testHardwareBreakpointIgnoresNonExecutableAddress, "Test hardware breakpoint ignores non-executable address", TEST_ENTRY_SERIAL},
    {testDormantExecutionBreakpointsKeepBlockExecution, "Test dormant execution breakpoints keep block execution", TEST_ENTRY_SERIAL},
    {testExecutionBreakpointMappingChanges, "Test execution breakpoint mapping changes", TEST_ENTRY_SERIAL},
    {testExecutionBreakpointSharedAddressSpace, "Test execution breakpoint shared address space", TEST_ENTRY_SERIAL},
    {testDataHardwareBreakpointRaisesTrap, "Test data hardware breakpoint raises trap", TEST_ENTRY_SERIAL},
    {testDefaultUserSegmentsUseGdtSelectors, "Test default user segments use GDT selectors", TEST_ENTRY_SERIAL},
    {testSignalHandlerSegmentsUseGdtSelectors, "Test signal handler segments use GDT selectors", TEST_ENTRY_SERIAL},
    {testWasmWin16PointerArithmetic, "Test Win16 pointer arithmetic", TEST_ENTRY_SERIAL},
    {testJitSegmentFaultLeavesCompiledBlock, "Test segment fault leaves compiled block", TEST_ENTRY_SERIAL},
    {testSignalReturnRefreshesCodeSegmentSize, "Test signal return refreshes code segment size", TEST_ENTRY_SERIAL},
    {testSignalAlternateStackDeliverySemantics, "Test alternate signal stack delivery semantics", TEST_ENTRY_SERIAL},
    {testSignalOnStackWithoutConfiguredAlternateStack, "Test SA_ONSTACK without an alternate stack", TEST_ENTRY_SERIAL},
    {testSigaltstackReportsActualStackState, "Test sigaltstack reports actual stack state", TEST_ENTRY_SERIAL},
    {testSignalReturnPreservesLoadedInvalidTlsSelector, "Test signal return preserves loaded invalid TLS selector", TEST_ENTRY_SERIAL},
    {testSignalReturnDiscardsHandlerLazyFlags, "Test signal return discards handler lazy flags", TEST_ENTRY_SERIAL},
    {testSignalHandlerClearsTraceFlagUntilReturn, "Test signal handler clears trace flag until return", TEST_ENTRY_SERIAL},
    {testSahf_0x09e, "Test Sahf 09e"},
    {testSahf_0x29e, "Test Sahf 29e"},
    {testLahf_0x09f, "Test Lahf 09f"},
    {testLahf_0x29f, "Test Lahf 29f"},
    {testMovAlOb_0x0a0, "Test Mov AL,Ob 0a0"},
    {testMovAlOb_0x2a0, "Test Mov AL,Ob 2a0"},
    {testMovAxOw_0x0a1, "Test Mov AX,Ow 0a1"},
    {testMovEaxOd_0x2a1, "Test Mov EAX,Od 2a1"},
    {testMovObAl_0x0a2, "Test Mov Ob,AL 0a2"},
    {testMovObAl_0x2a2, "Test Mov Ob,AL 2a2"},
    {testMovOwAx_0x0a3, "Test Mov Ow,AX 0a3"},
    {testMovOdEax_0x2a3, "Test Mov Od,EAX 2a3"},
    {testCallFar16_0x09a, "Test Call Far16 09a"},
    {testCallFar32_0x29a, "Test Call Far32 29a"},
    {testMovsb_0x0a4, "Test Movsb 0a4"},
    {testMovsb_0x2a4, "Test Movsb 2a4"},
    {testMovsw_0x0a5, "Test Movsw 0a5"},
    {testMovsd_0x2a5, "Test Movsd 2a5"},
    {testCmpsb_0x0a6, "Test Cmpsb 0a6"},
    {testCmpsb_0x2a6, "Test Cmpsb 2a6"},
    {testCmpsw_0x0a7, "Test Cmpsw 0a7"},
    {testCmpsd_0x2a7, "Test Cmpsd 2a7"},
    {testTestAlIb_0x0a8, "Test Test AL,Ib 0a8"},
    {testTestAlIb_0x2a8, "Test Test AL,Ib 2a8"},
    {testTestAxIw_0x0a9, "Test Test AX,Iw 0a9"},
    {testTestEaxId_0x2a9, "Test Test EAX,Id 2a9"},
    {testStosb_0x0aa, "Test Stosb 0aa"},
    {testStosb_0x2aa, "Test Stosb 2aa"},
    {testStosw_0x0ab, "Test Stosw 0ab"},
    {testStosd_0x2ab, "Test Stosd 2ab"},
    {testLodsb_0x0ac, "Test Lodsb 0ac"},
    {testLodsb_0x2ac, "Test Lodsb 2ac"},
    {testLodsw_0x0ad, "Test Lodsw 0ad"},
    {testLodsd_0x2ad, "Test Lodsd 2ad"},
    {testScasb_0x0ae, "Test Scasb 0ae"},
    {testScasb_0x2ae, "Test Scasb 2ae"},
    {testScasw_0x0af, "Test Scasw 0af"},
    {testScasd_0x2af, "Test Scasd 2af"},
    {testMmxMovd_0x36e_0x37e, "Test MMX Movd 36e/37e"},
    {testMmxMovq_0x36f_0x37f, "Test MMX Movq 36f/37f"},
    {testMmxUnpackPackCompare_0x360_0x361_0x362_0x363_0x364_0x365_0x366_0x367_0x368_0x369_0x36a_0x36b_0x374_0x375_0x376, "Test MMX Unpack/Pack/Compare"},
    {testMmxShiftImm_0x371_0x372_0x373, "Test MMX Shift Imm 371/372/373"},
    {testMmxShiftReg_0x3d1_0x3d2_0x3d3_0x3e1_0x3e2_0x3f1_0x3f2_0x3f3, "Test MMX Shift Reg"},
    {testMmxSaturatingArithmetic_0x3d8_0x3d9_0x3dc_0x3dd_0x3e8_0x3e9_0x3ec_0x3ed, "Test MMX Saturating Arithmetic"},
    {testMmxMultiplySubtract_0x3d4_0x3d5_0x3e5_0x3f5_0x3f8_0x3f9_0x3fa, "Test MMX Multiply/Subtract"},
    {testMmxPadd_0x3fc_0x3fd_0x3fe, "Test MMX Padd 3fc/3fd/3fe"},
    {testMmxLogic_0x3db_0x3df_0x3eb_0x3ef, "Test MMX Logic 3db/3df/3eb/3ef"},
    {testSseMovups_0x310_0x311, "Test SSE Movups 310/311"},
    {testSseMovss_0xf310_0xf311, "Test SSE Movss f310/f311"},
    {testSseLogic_0x354_0x355_0x356_0x357, "Test SSE Logic 354/355/356/357"},
    {testSseAddps_0x358, "Test SSE Addps 358"},
    {testSseMoveUnpack_0x312_0x313_0x316_0x317_0x328_0x329, "Test SSE Move/Unpack 312/313/316/317/328/329"},
    {testSseMovntps_0x32b, "Test SSE Movntps 32b"},
    {testSseConvert_0x32a_0x32c_0x32d, "Test SSE Convert 32a/32c/32d"},
    {testSseCompareFlags_0x32e_0x32f, "Test SSE Compare Flags 32e/32f"},
    {testSseMovmskAndApprox_0x350_0x351_0x352_0x353, "Test SSE Movmsk/Approx 350/351/352/353"},
    {testSseArithmetic_0xf358_0x359_0x35c_0x35d_0x35e_0x35f, "Test SSE Arithmetic 358/359/35c/35d/35e/35f"},
    {testSsePshufw_0x370, "Test SSE Pshufw 370"},
    {testSse2Move_0x110_0x310_0x111_0x311_0x112_0x113_0x116_0x117_0x128_0x129, "Test SSE2 Move"},
    {testSse2UnpackShuffle_0x114_0x115_0x160_0x161_0x162_0x168_0x169_0x16a_0x16c_0x16d_0x170_0x370_0x1c6, "Test SSE2 Unpack/Shuffle"},
    {testSse2PackCompare_0x163_0x164_0x165_0x166_0x167_0x16b_0x174_0x175_0x176, "Test SSE2 Pack/Compare"},
    {testSse2Shift_0x171_0x172_0x173_0x1d1_0x1d2_0x1d3_0x1e1_0x1e2_0x1f1_0x1f2_0x1f3, "Test SSE2 Shift"},
    {testSse2Convert_0x12a_0x32a_0x12c_0x32c_0x12d_0x32d_0x15a_0x35a_0x15b_0x35b_0x1e6_0x3e6, "Test SSE2 Convert"},
    {testSse2CompareFlags_0x12e_0x12f, "Test SSE2 Compare Flags"},
    {testSse2Arithmetic_0x151_0x351_0x154_0x155_0x156_0x157_0x158_0x358_0x159_0x359_0x15c_0x35c_0x15d_0x35d_0x15e_0x35e_0x15f_0x35f, "Test SSE2 Arithmetic"},
    {testSse2Transfers_0x16e_0x17e_0x37e_0x1d6_0x3d6_0x3c3_0x1e7_0x1f7, "Test SSE2 Transfers"},
    {testSse2PackedArithmetic_0x1d4_0x1d5_0x1d7_0x1d8_0x1d9_0x1da_0x1db_0x1dc_0x1dd_0x1de_0x1df_0x1e0_0x1e3_0x1e4_0x1e5_0x1e8_0x1e9_0x1ea_0x1eb_0x1ec_0x1ed_0x1ee_0x1ef_0x1f4_0x1f5_0x1f6_0x1f8_0x1f9_0x1fa_0x1fb_0x1fc_0x1fd_0x1fe, "Test SSE2 Packed Arithmetic"},
    {testMovR8Ib_0x0b0, "Test Mov R8,Ib 0b0"},
    {testMovR8Ib_0x2b0, "Test Mov R8,Ib 2b0"},
    {testMovR16Iw_0x0b8, "Test Mov R16,Iw 0b8"},
    {testMovR32Id_0x2b8, "Test Mov R32,Id 2b8"},
    {testShiftE8Ib_0x0c0, "Test Shift E8,Ib 0c0"},
    {testShiftE8Ib_0x2c0, "Test Shift E8,Ib 2c0"},
    {testShiftE16Ib_0x0c1, "Test Shift E16,Ib 0c1"},
    {testShiftE32Ib_0x2c1, "Test Shift E32,Ib 2c1"},
    {testMovE8Ib_0x0c6, "Test Mov E8,Ib 0c6"},
    {testMovE8Ib_0x2c6, "Test Mov E8,Ib 2c6"},
    {testMovE16Iw_0x0c7, "Test Mov E16,Iw 0c7"},
    {testMovE32Id_0x2c7, "Test Mov E32,Id 2c7"},
    {testLesR16M16_0x0c4, "Test Les R16,M16 c4"},
    {testLesR32M32_0x2c4, "Test Les R32,M32 2c4"},
    {testLdsR16M16_0x0c5, "Test Lds R16,M16 c5"},
    {testLdsR32M32_0x2c5, "Test Lds R32,M32 2c5"},
    {testRetn16Iw_0x0c2, "Test Retn16,Iw 0c2"},
    {testRetn32Iw_0x2c2, "Test Retn32,Iw 2c2"},
    {testRetn16_0x0c3, "Test Retn16 0c3"},
    {testRetn32_0x2c3, "Test Retn32 2c3"},
    {testCallJw_0x0e8, "Test Call Jw 0e8"},
    {testCallJd_0x2e8, "Test Call Jd 2e8"},
    {testCallR16_0x0ff, "Test Call R16 0ff"},
    {testCallE16_0x0ff, "Test Call E16 0ff"},
    {testCallFarE16_0x0ff, "Test Call Far E16 0ff"},
    {testCallR32_0x2ff, "Test Call R32 2ff"},
    {testCallE32_0x2ff, "Test Call E32 2ff"},
    {testCallFarE32_0x2ff, "Test Call Far E32 2ff"},
    {testEnter16_0x0c8, "Test Enter16 0c8"},
    {testEnter32_0x2c8, "Test Enter32 2c8"},
    {testLeave16_0x0c9, "Test Leave16 0c9"},
    {testLeave32_0x2c9, "Test Leave32 2c9"},
    {testShiftE8_0x0d0, "Test Shift E8,1 0d0"},
    {testShiftE8_0x2d0, "Test Shift E8,1 2d0"},
    {testShiftE16_0x0d1, "Test Shift E16,1 0d1"},
    {testShiftE32_0x2d1, "Test Shift E32,1 2d1"},
    {testShiftE8Cl_0x0d2, "Test Shift E8,CL 0d2"},
    {testShiftE8Cl_0x2d2, "Test Shift E8,CL 2d2"},
    {testShiftE16Cl_0x0d3, "Test Shift E16,CL 0d3"},
    {testShiftE32Cl_0x2d3, "Test Shift E32,CL 2d3"},
    {testShiftRotateCarryLoop, "Test SHR/RCL bit reversal with LOOPNZ"},
    {testRotatePreservedConditions, "Test rotate preserves lazy ZF/SF across block entries"},
    {testAam_0x0d4, "Test AAM 0d4"},
    {testAad_0x0d5, "Test AAD 0d5"},
    {testSalc_0x0d6, "Test Salc 0d6"},
    {testSalc_0x2d6, "Test Salc 2d6"},
    {testXlat_0x0d7, "Test Xlat 0d7"},
    {testXlat_0x2d7, "Test Xlat 2d7"},
    {testFpuD8_0x0d8, "Test FPU D8 0d8"},
    {testFpuD8_0x2d8, "Test FPU D8 2d8"},
    {testFpuD9_0x0d9, "Test FPU D9 0d9"},
    {testFpuD9_0x2d9, "Test FPU D9 2d9"},
    {testFpuDA_0x0da, "Test FPU DA 0da"},
    {testFpuDA_0x2da, "Test FPU DA 2da"},
    {testFpuDB_0x0db, "Test FPU DB 0db"},
    {testFpuDB_0x2db, "Test FPU DB 2db"},
    {testFpuDC_0x0dc, "Test FPU DC 0dc"},
    {testFpuDC_0x2dc, "Test FPU DC 2dc"},
    {testFpuDD_0x0dd, "Test FPU DD 0dd"},
    {testFpuDD_0x2dd, "Test FPU DD 2dd"},
    {testFpuDE_0x0de, "Test FPU DE 0de"},
    {testFpuDE_0x2de, "Test FPU DE 2de"},
    {testFpuDF_0x0df, "Test FPU DF 0df"},
    {testFpuDF_0x2df, "Test FPU DF 2df"},
    {testLoopnz_0x0e0, "Test LoopNZ 0e0"},
    {testLoopnz_0x2e0, "Test LoopNZ 2e0"},
    {testLoopz_0x0e1, "Test LoopZ 0e1"},
    {testLoopz_0x2e1, "Test LoopZ 2e1"},
    {testLoop_0x0e2, "Test Loop 0e2"},
    {testLoop_0x2e2, "Test Loop 2e2"},
    {testJcxz_0x0e3, "Test Jcxz 0e3"},
    {testJecxz_0x2e3, "Test Jecxz 2e3"},
    {testJmpJw_0x0e9, "Test Jmp Jw 0e9"},
    {testJmpJd_0x2e9, "Test Jmp Jd 2e9"},
    {testCmc_0x0f5, "Test Cmc 0f5"},
    {testCmc_0x2f5, "Test Cmc 2f5"},
    {testTestE8Ib_0x0f6, "Test Test E8,Ib 0f6"},
    {testTestE8IbAlias_0x0f6, "Test Test E8,Ib /1 0f6"},
    {testNotE8_0x0f6, "Test Not E8 0f6"},
    {testNegE8_0x0f6, "Test Neg E8 0f6"},
    {testMulR8E8_0x0f6, "Test Mul R8/E8 0f6"},
    {testIMulR8E8_0x0f6, "Test IMul R8/E8 0f6"},
    {testDivR8E8_0x0f6, "Test Div R8/E8 0f6"},
    {testIDivR8E8_0x0f6, "Test IDiv R8/E8 0f6"},
    {testTestE8Ib_0x2f6, "Test Test E8,Ib 2f6"},
    {testTestE8IbAlias_0x2f6, "Test Test E8,Ib /1 2f6"},
    {testNotE8_0x2f6, "Test Not E8 2f6"},
    {testNegE8_0x2f6, "Test Neg E8 2f6"},
    {testMulR8E8_0x2f6, "Test Mul R8/E8 2f6"},
    {testIMulR8E8_0x2f6, "Test IMul R8/E8 2f6"},
    {testDivR8E8_0x2f6, "Test Div R8/E8 2f6"},
    {testIDivR8E8_0x2f6, "Test IDiv R8/E8 2f6"},
    {testTestE16Iw_0x0f7, "Test Test E16,Iw 0f7"},
    {testTestE16IwAlias_0x0f7, "Test Test E16,Iw /1 0f7"},
    {testNotE16_0x0f7, "Test Not E16 0f7"},
    {testNegE16_0x0f7, "Test Neg E16 0f7"},
    {testMulR16E16_0x0f7, "Test Mul R16/E16 0f7"},
    {testIMulR16E16_0x0f7, "Test IMul R16/E16 0f7"},
    {testDivR16E16_0x0f7, "Test Div R16/E16 0f7"},
    {testIDivR16E16_0x0f7, "Test IDiv R16/E16 0f7"},
    {testTestE32Id_0x2f7, "Test Test E32,Id 2f7"},
    {testTestE32IdAlias_0x2f7, "Test Test E32,Id /1 2f7"},
    {testNotE32_0x2f7, "Test Not E32 2f7"},
    {testNegE32_0x2f7, "Test Neg E32 2f7"},
    {testMulR32E32_0x2f7, "Test Mul R32/E32 2f7"},
    {testIMulR32E32_0x2f7, "Test IMul R32/E32 2f7"},
    {testDivR32E32_0x2f7, "Test Div R32/E32 2f7"},
    {testIDivR32E32_0x2f7, "Test IDiv R32/E32 2f7"},
    {testClc_0x0f8, "Test Clc 0f8"},
    {testClc_0x2f8, "Test Clc 2f8"},
    {testStc_0x0f9, "Test Stc 0f9"},
    {testStc_0x2f9, "Test Stc 2f9"},
    {testIncR8_0x0fe, "Test Inc R8 0fe"},
    {testIncE8_0x0fe, "Test Inc E8 0fe"},
    {testDecR8_0x0fe, "Test Dec R8 0fe"},
    {testDecE8_0x0fe, "Test Dec E8 0fe"},
    {testIncE16_0x0ff, "Test Inc E16 0ff"},
    {testDecE16_0x0ff, "Test Dec E16 0ff"},
    {testJmpE16_0x0ff, "Test Jmp E16 0ff"},
    {testJmpFarE16_0x0ff, "Test Jmp Far E16 0ff"},
    {testPushE16_0x0ff, "Test Push E16 0ff"},
    {testIncE32_0x2ff, "Test Inc E32 2ff"},
    {testDecE32_0x2ff, "Test Dec E32 2ff"},
    {testJmpE32_0x2ff, "Test Jmp E32 2ff"},
    {testJmpFarE32_0x2ff, "Test Jmp Far E32 2ff"},
    {testPushE32_0x2ff, "Test Push E32 2ff"},
    {testCmovR16E16_0x140_0x14f, "Test Cmov R16,E16 140-14f"},
    {testCmovR32E32_0x340_0x34f, "Test Cmov R32,E32 340-34f"},
    {testSetE8_0x190_0x19f, "Test Set E8 190-19f"},
    {testSetE8_0x390_0x39f, "Test Set E8 390-39f"},
    {testBtE16R16_0x1a3, "Test Bt E16,R16 1a3"},
    {testBtE32R32_0x3a3, "Test Bt E32,R32 3a3"},
    {testShldE16R16Ib_0x1a4, "Test Shld E16,R16,Ib 1a4"},
    {testShldE32R32Ib_0x3a4, "Test Shld E32,R32,Ib 3a4"},
    {testShldE16R16Cl_0x1a5, "Test Shld E16,R16,CL 1a5"},
    {testShldE32R32Cl_0x3a5, "Test Shld E32,R32,CL 3a5"},
    {testBtsE16R16_0x1ab, "Test Bts E16,R16 1ab"},
    {testBtsE32R32_0x3ab, "Test Bts E32,R32 3ab"},
    {testShrdE16R16Ib_0x1ac, "Test Shrd E16,R16,Ib 1ac"},
    {testShrdE32R32Ib_0x3ac, "Test Shrd E32,R32,Ib 3ac"},
    {testShrdE16R16Cl_0x1ad, "Test Shrd E16,R16,CL 1ad"},
    {testShrdE32R32Cl_0x3ad, "Test Shrd E32,R32,CL 3ad"},
    {testIMulR16E16_0x1af, "Test IMUL R16,E16 1af"},
    {testIMulR32E32_0x3af, "Test IMUL R32,E32 3af"},
    {testLssR16M16_0x1b2, "Test Lss R16,M16 1b2"},
    {testLssR32M32_0x3b2, "Test Lss R32,M32 3b2"},
    {testLfsR16M16_0x1b4, "Test Lfs R16,M16 1b4"},
    {testLfsR32M32_0x3b4, "Test Lfs R32,M32 3b4"},
    {testLgsR16M16_0x1b5, "Test Lgs R16,M16 1b5"},
    {testLgsR32M32_0x3b5, "Test Lgs R32,M32 3b5"},
    {testBtrE16R16_0x1b3, "Test Btr E16,R16 1b3"},
    {testBtrE32R32_0x3b3, "Test Btr E32,R32 3b3"},
    {testMovzxR16E8_0x1b6, "Test Movzx R16,E8 1b6"},
    {testMovzxR32E8_0x3b6, "Test Movzx R32,E8 3b6"},
    {testMovzxR32E16_0x3b7, "Test Movzx R32,E16 3b7"},
    {testGroup8E16Ib_0x1ba, "Test Group8 E16,Ib 1ba"},
    {testGroup8E32Ib_0x3ba, "Test Group8 E32,Ib 3ba"},
    {testBtcE16R16_0x1bb, "Test Btc E16,R16 1bb"},
    {testBtcE32R32_0x3bb, "Test Btc E32,R32 3bb"},
    {testBsfR16E16_0x1bc, "Test Bsf R16,E16 1bc"},
    {testBsfR32E32_0x3bc, "Test Bsf R32,E32 3bc"},
    {testBsrR16E16_0x1bd, "Test Bsr R16,E16 1bd"},
    {testBsrR32E32_0x3bd, "Test Bsr R32,E32 3bd"},
    {testMovsxR16E8_0x1be, "Test Movsx R16,E8 1be"},
    {testMovsxR32E8_0x3be, "Test Movsx R32,E8 3be"},
    {testMovsxR32E16_0x3bf, "Test Movsx R32,E16 3bf"},
    {testXaddE8R8_0x1c0, "Test Xadd E8,R8 1c0"},
    {testXaddE8R8_0x3c0, "Test Xadd E8,R8 3c0"},
    {testXaddE16R16_0x1c1, "Test Xadd E16,R16 1c1"},
    {testXaddE32R32_0x3c1, "Test Xadd E32,R32 3c1"},
    {testSseCompareImmediate_0x3c2, "Test SSE Compare Immediate 3c2"},
    {testSseInsertExtractShuffle_0x1c4_0x3c4_0x1c5_0x3c5_0x3c6, "Test SSE Insert/Extract/Shuffle"},
    {testSseShuffleAllMasks, "Test SSE shuffle all masks and aliases"},
    {testArmScalarTruncateBoundaries, "Test ARM scalar truncation boundaries"},
    {testCmpXchg8b_0x3c7, "Test CmpXchg8b 3c7"},
    {testBswap_0x3c8_0x3cf, "Test Bswap 3c8-3cf"},
    {testFxsave_0x3ae, "Test Fxsave 3ae"},
    {testFxrstor_0x3ae, "Test Fxrstor 3ae"},
    {testMmxPmovmskb_0x3d7, "Test MMX Pmovmskb 3d7"},
    {testMmxPminub_0x3da, "Test MMX Pminub 3da"},
    {testMmxPmaxub_0x3de, "Test MMX Pmaxub 3de"},
    {testMmxPavgb_0x3e0, "Test MMX Pavgb 3e0"},
    {testMmxPavgw_0x3e3, "Test MMX Pavgw 3e3"},
    {testMmxPmulhuw_0x3e4, "Test MMX Pmulhuw 3e4"},
    {testMmxMovntq_0x3e7, "Test MMX Movntq 3e7"},
    {testMmxPminsw_0x3ea, "Test MMX Pminsw 3ea"},
    {testMmxPmaxsw_0x3ee, "Test MMX Pmaxsw 3ee"},
    {testMmxPsadbw_0x3f6, "Test MMX Psadbw 3f6"},
    {testMmxMaskmovq_0x3f7, "Test MMX Maskmovq 3f7"},
    {testSelfModifying, "Test Self Modifying Code"},
    {testSelfModifyingMovsb, "Test Self Modifying Code using movsb"},
    {testSelfModifyingFront, "Test Self Modifying Code Same Block(Previous)"},
    {testSelfModifyingBack, "Test Self Modifying Code Same Block(Next)"},
    {testCodePageCopyOnWriteReferences, "Test code-page copy-on-write references"},
    {testLinearMemoryAliasAndFaults, "Test linear-memory alias and fault handling", TEST_ENTRY_SERIAL},
    {testLinearMemoryMmuFallbackBoundaries, "Test linear-memory fallback across unrelated backing pages", TEST_ENTRY_SERIAL},
    {testLinearMemoryFileFirstTouches, "Test linear-memory file and COW first touches", TEST_ENTRY_SERIAL},
    {testLinearMemoryWraparound, "Test linear-memory wraparound loads and stores", TEST_ENTRY_SERIAL},
    {testJitMemoryReadOperands, "Test JIT memory operand fault recovery", TEST_ENTRY_SERIAL},
    {testJitMemoryReadFaultState, "Test JIT memory load preserves fault state", TEST_ENTRY_SERIAL},
    {testLinearMemoryCloneMappings, "Test linear-memory COW and shared clone mappings", TEST_ENTRY_SERIAL},
    {testLinearMemoryCodeInvalidation, "Test linear-memory code invalidation", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_OPENGL
    {testOpenGLLinearMemory, "Test OpenGL linear-memory spans and fallback", TEST_ENTRY_SERIAL},
    {testOpenGLLinearMemoryWrites, "Test OpenGL linear-memory COW and code writes", TEST_ENTRY_SERIAL},
    {testOpenGLMarshalPointerWidths, "Test OpenGL guest pointer widths", TEST_ENTRY_SERIAL},
#endif
    {testDecodedOpLargeRangeRemoval, "Test decoded op large-range removal"},
    {testJitOverlappingBlockUnmap, "Test JIT overlapping block unmap", TEST_ENTRY_SERIAL},
    {testJitOverlappingBlockRemoveCode, "Test JIT overlapping block code removal", TEST_ENTRY_SERIAL},
    {testJitOverlappingBlockOwnership, "Test JIT overlapping block ownership", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_MULTI_THREADED
    {testDecodedOpInvalidationDefersCrossThreadReuse, "Test decoded op invalidation defers cross-thread reuse"},
    {testDecodedOpCacheCloneExecDetach, "Test decoded op cache CLONE_VM exec detach"},
    {testDecodedOpPreparedMultiRangeRemoval, "Test decoded op prepared multi-range removal"},
    {testDecodedOpCachePublishesCompleteChain, "Test decoded op cache publishes complete chains"},
    {testLockedInc, "Test Multi-threaded locked inc"},
    {testLockedIncAgainstPlainStore, "Test Multi-threaded locked inc against plain store"},
    {testLockedCmpXchgAgainstPlainStore, "Test Multi-threaded locked cmpxchg against plain store"},
    {testImplicitLockedXchgAgainstPlainStore, "Test Multi-threaded implicit locked xchg against plain store"},
    {testLockedCmpXchgFailureAgainstPlainStore, "Test Multi-threaded locked cmpxchg failure against plain store"},
    {testLockedXaddAgainstPlainStore, "Test Multi-threaded locked xadd against plain store"},
    {testPlainReadAgainstLockedWrite, "Test Multi-threaded plain read against locked write"},
    {testLockedAdditionalFamilies, "Test Multi-threaded additional locked operation families"},
    {testLockedCmpXchg8bAgainstPlainStore, "Test Multi-threaded locked cmpxchg8b against plain store"},
    {testLockedPageBoundaryNoPartialWrite, "Test locked page-boundary write has no partial update"},
    {testLockedMemoryFaults, "Test locked memory faults preserve guest state"},
    {testImplicitLockedXchgSelfModifyingCode, "Test implicit locked xchg invalidates self-modifying code"},
    {testPlainMemoryOrdering, "Test Multi-threaded plain x86 memory ordering"},
    {testLockedWidthsAndAlignmentAgainstPlainStore, "Test Multi-threaded locked widths and alignment against plain store"},
    {testLockedMemoryOrdering, "Test Multi-threaded locked memory ordering"},
#endif
    {testWaitPid, "Test waitpid child selection"},
    {testX11ImageIncludeInferiors, "Test X11 image IncludeInferiors and child coordinates"},
    {testX11ClearArea, "Test X11 ClearArea backgrounds, clipping and exposures"},
    {testX11MapBackground, "Test X11 map and remap backgrounds"},
    {testX11ImageScanlinePadding, "Test X11 image scanline padding"},
    {testX11GetImageBounds, "Test X11 image capture bounds and padding"},
    {testX11MonochromeCopy, "Test X11 monochrome copy bit offsets, bounds and overlap"},
    {testX11ImageReadback, "Test X11 window readback and cursor save/restore"},
    {testX11PalettedDrawing, "Test X11 paletted drawing and clipping"},
    {testX11PatternFills, "Test X11 tiled and stippled rectangle fills"},
    {testX11ImageRasterOperations, "Test X11 image raster operations and clipping"},
    {testX11PaletteInvalidation, "Test X11 shared palette invalidation"},
    {testX11HiddenWindowInvalidation, "Test X11 hidden window redraw invalidation"},
    {testX11DialogFocusRevert, "Test X11 focus returns to a closing dialog's owner"},
    {testX11DisplayWindowCleanup, "Test X11 display close and process exit destroy owned windows"},
    {testX11WindowAttributes, "Test X11 window attributes across clients and remapping"},
    {testX11QueryTree, "Test X11 query tree across clients and reparenting"},
    {testX11ConfigureStacking, "Test X11 sibling and conditional stacking"},
    {testX11PointerGrabOwnership, "Test X11 pointer grab ownership across clients"},
    {testX11CursorLifetime, "Test X11 cursor lifetime after XFreeCursor"},
#if defined(BOXEDWINE_OPENGL_SDL) && defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
    {testSDLGlWindowRemovalLockOrder, "Test SDL GL window removal lock order", TEST_ENTRY_SERIAL},
    {testSDLGlWindowCreationFailure, "Test SDL GL temporary window creation failure", TEST_ENTRY_SERIAL},
    {testSDLGlConcurrentInitialization, "Test SDL GL concurrent initialization", TEST_ENTRY_SERIAL},
    {testSDLGlThreadExitReleasesBinding, "Test SDL GL thread exit releases binding", TEST_ENTRY_SERIAL},
#endif
    {testWaitPidPublicationLockOrder, "Test waitpid process publication lock order", TEST_ENTRY_SERIAL},
    {testProcessSignalWakesSigwaitMask, "Test process signal wakes sigwait mask"},
    {testSigsuspendRestoresMaskAndReturnsEintr, "Test sigsuspend restores full masks and returns EINTR"},
    {testSignalMaskInheritanceAndExec, "Test signal masks survive fork, thread creation and exec", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_MULTI_THREADED
    {testBlockedThreadSignalStartsHandler, "Test blocked thread signal starts handler"},
    {testBlockedThreadSigquitStartsHandlerImmediately, "Test blocked thread SIGQUIT starts handler immediately"},
    {testMemoryThreadCleanupUsesMemoryMutex, "Test memory thread cleanup uses memory mutex"},
    {testPtraceResumeCannotLoseWakeup, "Test ptrace resume cannot lose wakeup", TEST_ENTRY_SERIAL},
#endif
    {testLastThreadDeletionRetainsMemoryWrapper, "Test last thread deletion retains memory wrapper", TEST_ENTRY_SERIAL},
    {testExitGroupPublishesStatusAfterCleanup, "Test exit_group publishes status after cleanup", TEST_ENTRY_SERIAL},
    {testTerminationPinsThreadDuringLookup, "Test termination pins thread during lookup", TEST_ENTRY_SERIAL},
    {testSigsuspendWakeRetainsConditionsUnderThreadLock, "Test sigsuspend wake retains conditions under thread lock", TEST_ENTRY_SERIAL},
    {testNativeThreadAffinity, "Test native thread CPU affinity", TEST_ENTRY_SERIAL},
    {testCpuCountConfiguration, "Test CPU count cache across affinity changes", TEST_ENTRY_SERIAL},
    {testThreadStartPublishesHandleBeforeEntry, "Test thread start publishes handle before entry", TEST_ENTRY_SERIAL},
    {testOpenHandlePublicationLifetime, "Test open handle publication and destruction lifetime", TEST_ENTRY_SERIAL},
    {testResolvedFileOpenAfterUnlink, "Test resolved file open after unlink rejects replacement", TEST_ENTRY_SERIAL},
    {testCreateFileResolutionAndIdentity, "Test file creation preserves pathname identity and resolution", TEST_ENTRY_SERIAL},
    {testCreateFileWinnerInitializesMode, "Test file creation winner initializes permissions", TEST_ENTRY_SERIAL},
    {testHardLinksShareIdentityDataAndXattrs, "Test hard links share identity, data, and xattrs", TEST_ENTRY_SERIAL},
    {testFileCacheIdentitySurvivesRenameAndHardLink, "Test mapped-file cache identity survives rename and hard link", TEST_ENTRY_SERIAL},
    {testHostFolderSyncUpdatesLoadedChildren, "Test host folder sync updates loaded children", TEST_ENTRY_SERIAL},
    {testHostMountPermissions, "Test writable host mounts preserve explicit permissions", TEST_ENTRY_SERIAL},
    {testSharedFileMappingGrowthKeepsPagesShared, "Test shared file mapping stays shared after growth", TEST_ENTRY_SERIAL},
    {testSharedFileMappingTruncateClearsResidentBytes, "Test shared file mapping clears resident bytes after truncate", TEST_ENTRY_SERIAL},
    {testSharedMappedWriteIsVisibleToPread, "Test shared mapped write is visible to pread", TEST_ENTRY_SERIAL},
    {testMappedFileCacheLinearBlockAlignment, "Test mapped-file cache linear block alignment", TEST_ENTRY_SERIAL},
    {testPwriteUpdatesResidentSharedMapping, "Test pwrite updates resident shared mapping", TEST_ENTRY_SERIAL},
    {testExtendingPwriteAdvancesMappedFileCacheLength, "Test extending pwrite advances mapped-file cache length", TEST_ENTRY_SERIAL},
    {testMappedFileMutationOperationOrdering, "Test mapped-file mutation operation ordering", TEST_ENTRY_SERIAL},
    {testMmapLengthReconcileOrdersWithFileMutation, "Test mmap length reconcile orders with file mutation", TEST_ENTRY_SERIAL},
    {testWritebackPreparationOrdersWithFileMutation, "Test writeback preparation orders with file mutation", TEST_ENTRY_SERIAL},
    {testMappedAppendDescriptorWritebackIsPositioned, "Test mapped append descriptor writeback is positioned", TEST_ENTRY_SERIAL},
    {testMappedWritebackResultSemantics, "Test mapped writeback result semantics", TEST_ENTRY_SERIAL},
    {testMappedAppendWithoutPositionedWriteTargetFailsCleanly, "Test mapped append without positioned write target fails cleanly", TEST_ENTRY_SERIAL},
    {testExactEndMsyncPersistsSharedMappedBytes, "Test exact-end msync persists shared mapped bytes", TEST_ENTRY_SERIAL},
    {testPrivateMsyncDoesNotPersistCowBytes, "Test private msync does not persist COW bytes", TEST_ENTRY_SERIAL},
    {testMappedCacheTeardownPersistsSharedBytes, "Test mapped cache teardown persists shared bytes", TEST_ENTRY_SERIAL},
    {testFinalMappedRetirementOrdersWithDescriptorMutation, "Test final mapped retirement orders with descriptor mutation", TEST_ENTRY_SERIAL},
    {testMappedWritebackPreparationAllocationFailure, "Test mapped writeback preparation allocation failure", TEST_ENTRY_SERIAL},
    {testMappedRetirementSurvivesProcessDestruction, "Test mapped retirement survives process destruction", TEST_ENTRY_SERIAL},
    {testFinalMappedRetirementIoErrorIsRetryable, "Test final mapped retirement I/O error is retryable", TEST_ENTRY_SERIAL},
    {testFinalMappedRetirementShortWriteIsRetryable, "Test final mapped retirement short write is retryable", TEST_ENTRY_SERIAL},
    {testFinalMappedRetirementSerializesNewRetain, "Test final mapped retirement serializes a new retain", TEST_ENTRY_SERIAL},
    {testMmapRejectsFileOffsetOverflowBeforeReplacement, "Test mmap rejects file offset overflow before replacement", TEST_ENTRY_SERIAL},
    {testMlockValidatesMappedAccessibleRange, "Test mlock validates mapped accessible ranges", TEST_ENTRY_SERIAL},
    {testEventWriteAcceptsReadOnlySource, "Test eventfd write accepts read-only source", TEST_ENTRY_SERIAL},
    {testJoystickReportReads, "Test winebus joystick snapshots, partial reads and disconnect", TEST_ENTRY_SERIAL},
    {testEventReadPreservesPrivateClone, "Test eventfd read preserves private clone", TEST_ENTRY_SERIAL},
    {testMemoryCompareAcceptsReadOnlyPages, "Test memory comparison accepts read-only pages", TEST_ENTRY_SERIAL},
    {testMmapHintPastGuestEnd, "Test mmap hint past guest end", TEST_ENTRY_SERIAL},
    {testMmapFinalGuestPage, "Test mmap and mremap through the final guest page", TEST_ENTRY_SERIAL},
    {testMmapFragmentedAddressSpace, "Test mmap uses the last guest-aligned hole", TEST_ENTRY_SERIAL},
    {testFpuCachedRounding, "Test cached x87 rounding independent of host SSE control", TEST_ENTRY_SERIAL},
    {testShmCloneVm, "Test shared System V attachments across CLONE_VM", TEST_ENTRY_SERIAL},
    {testMremapShrinkAtomic, "Test mremap shrink excludes concurrent replacement", TEST_ENTRY_SERIAL},
    {testMremapRangeValidation, "Test mremap source and growth bounds", TEST_ENTRY_SERIAL},
    {testMremapAreaBoundary, "Test mremap stays within its allocation area", TEST_ENTRY_SERIAL},
    {testMremapAfterFutexWake, "Test mremap after futex wake", TEST_ENTRY_SERIAL},
    {testMremapNativeMemory, "Test mremap preserves native buffer ownership", TEST_ENTRY_SERIAL},
    {testMremapNativePageCopy, "Test mremap copies the full unguarded native page", TEST_ENTRY_SERIAL},
    {testShmatAllocationFailure, "Test shmat rolls back attachment allocation failure", TEST_ENTRY_SERIAL},
    {testMremapShmShrink, "Test System V shrink preserves aliases and reused tail pages", TEST_ENTRY_SERIAL},
    {testMremapShmAttachment, "Test mremap preserves System V attachments", TEST_ENTRY_SERIAL},
    {testShmdtPreservesReplacements, "Test shmdt preserves replacement mappings", TEST_ENTRY_SERIAL},
    {testMremapPreservesCallback, "Test mremap preserves the callback page", TEST_ENTRY_SERIAL},
    {testShmatPreservesFileMapping, "Test shmat preserves dirty file mappings", TEST_ENTRY_SERIAL},
    {testMmapFixedPreservesCallback, "Test fixed mmap preserves the callback page", TEST_ENTRY_SERIAL},
    {testMremapBoxedwineAllocation, "Test mremap keeps Boxedwine allocations in place", TEST_ENTRY_SERIAL},
    {testShmdtPreparationFailure, "Test shmdt preserves every fragment on preparation failure", TEST_ENTRY_SERIAL},
    {testMremapHighAreaExhausted, "Test mremap with high area exhausted", TEST_ENTRY_SERIAL},
    {testMremapKeepsLinearMemory, "Test mremap keeps direct access to moved pages", TEST_ENTRY_SERIAL},
    {testLinearMemoryPoolAllocationFailure, "Test grouped linear pool allocation rollback", TEST_ENTRY_SERIAL},
    {testMremapLinearMemoryAllocationFailure, "Test mremap falls back after grouped backing allocation failure", TEST_ENTRY_SERIAL},
    {testMunmapPreservesCallback, "Test munmap preserves the callback page", TEST_ENTRY_SERIAL},
    {testShmdtReusedAddress, "Test shmdt detaches every attachment at a reused address", TEST_ENTRY_SERIAL},
    {testShmdtUnmappedOlderAttachment, "Test shmdt after munmap removes the older attachment", TEST_ENTRY_SERIAL},
    {testShmdtFullyUnmapped, "Test shmdt after munmap or MAP_FIXED removes the last shared page", TEST_ENTRY_SERIAL},
    {testShmdtCloneSnapshot, "Test child shmdt after parent munmap during clone", TEST_ENTRY_SERIAL},
    {testInitialStackLinearAlignment, "Test initial stack linear alignment", TEST_ENTRY_SERIAL},
    {testArmLinearReadAddress, "Test ARM linear read address", TEST_ENTRY_SERIAL},
    {testArmScalarZeroLanes, "Test ARM scalar zero lanes", TEST_ENTRY_SERIAL},
    {testArmScalarZeroFaults, "Test ARM scalar zero fault recovery", TEST_ENTRY_SERIAL},
    {testCloneVmCompiledEntryHelpers, "Test CLONE_VM child enters compiled parent code", TEST_ENTRY_SERIAL},
    {testMmapStackEndAlignment, "Test mmap thread stack end alignment", TEST_ENTRY_SERIAL},
    {testMmapAddressSelection, "Test mmap address hint and area fallback", TEST_ENTRY_SERIAL},
    {testElfInterpreterHonorsProgramHeaderCount, "Test ELF interpreter program header count", TEST_ENTRY_SERIAL},
    {testArmScalarZeroLanePropagation, "Test ARM scalar zero lane propagation", TEST_ENTRY_SERIAL},
    {testArmScalarZeroDirectOps, "Test ARM direct scalar zero-lane operations", TEST_ENTRY_SERIAL},
    {testJitScalarSseRegions, "Test JIT scalar SSE regions", TEST_ENTRY_SERIAL},
    {testJitDivideFallbackRunsOnce, "Test JIT divide fallback runs once", TEST_ENTRY_SERIAL},
    {testJitFallbackEipUsesLiveCsBase, "Test JIT fallback EIP uses the live CS base", TEST_ENTRY_SERIAL},
    {testLockedReadModifyWrite32, "Test lock-prefixed 32-bit read-modify-write", TEST_ENTRY_SERIAL},
    {testLockedCmpxchg8b, "Test lock-prefixed cmpxchg8b", TEST_ENTRY_SERIAL},
    {testRuntimeLazyConditions, "Test conditions on run-time lazy flag types", TEST_ENTRY_SERIAL},
    {testNativePureFpuHelpers, "Test native x87 math helpers", TEST_ENTRY_SERIAL},
    {testNativeKnownLazyFlagType, "Test native known lazy flag type", TEST_ENTRY_SERIAL},
    {testNativeKnownLazyFlagFaults, "Test native known lazy flag fault recovery", TEST_ENTRY_SERIAL},
    {testMsyncRejectsUnmappedFileRange, "Test msync rejects unmapped file range", TEST_ENTRY_SERIAL},
    {testMsyncFlushesRangeAcrossFixedFileOverlay, "Test msync flushes range across fixed file overlay", TEST_ENTRY_SERIAL},
    {testMsyncValidatesArgumentsAndAcceptsAnonymousRanges, "Test msync validates arguments and accepts anonymous ranges", TEST_ENTRY_SERIAL},
    {testMsyncSnapshotSurvivesConcurrentPrefixTrim, "Test msync snapshot survives concurrent prefix trim", TEST_ENTRY_SERIAL},
    {testMremapRoundsNonAlignedShrink, "Test mremap rounds non-aligned shrink", TEST_ENTRY_SERIAL},
    {testFileBackedMremapGrowthIsRejected, "Test file-backed mremap growth is rejected", TEST_ENTRY_SERIAL},
    {testMprotectRejectsWriteAcrossReadOnlySharedMapping, "Test mprotect rejects write across read-only shared mapping", TEST_ENTRY_SERIAL},
    {testUnmapNativeMemoryRemovesOffsetReservation, "Test native memory unmap removes offset reservation", TEST_ENTRY_SERIAL},
    {testMappedFileOffsetPageIndexBoundary, "Test mapped-file offset page-index boundary", TEST_ENTRY_SERIAL},
    {testMiddleFixedOverlayRekeysRightFileMapping, "Test middle fixed overlay rekeys right file mapping", TEST_ENTRY_SERIAL},
    {testClonePreservesMappedLeasePieceGrouping, "Test clone preserves mapped lease piece grouping", TEST_ENTRY_SERIAL},
    {testCloneRetirementDiagnosticsAreIndependent, "Test clone retirement diagnostics are independent", TEST_ENTRY_SERIAL},
    {testCloneNewLeaseRehashFailureIsTransactional, "Test clone new lease rehash failure is transactional", TEST_ENTRY_SERIAL},
    {testCloneReusedLeaseInsertionFailureIsTransactional, "Test clone reused lease insertion failure is transactional", TEST_ENTRY_SERIAL},
    {testClonePostLeaseFailureDoesNotPublishProcess, "Test clone post-lease failure does not publish a process", TEST_ENTRY_SERIAL},
    {testCloneMemoryAndMappedSnapshotIsAtomic, "Test clone memory and mapped-file snapshot is atomic", TEST_ENTRY_SERIAL},
    {testCloneReservationDefersFinalRetirement, "Test clone reservation defers final mapped retirement", TEST_ENTRY_SERIAL},
    {testConcurrentMappedLeaseDetachRetiresExactlyOnce, "Test concurrent mapped lease detach retires exactly once", TEST_ENTRY_SERIAL},
    {testConcurrentProcessCleanupRunsOnce, "Test concurrent process cleanup runs once", TEST_ENTRY_SERIAL},
    {testCloneVmFailureDoesNotDestroySourceMemory, "Test failed CLONE_VM construction preserves source memory", TEST_ENTRY_SERIAL},
    {testProcessPublicationIsFinal, "Test process publication is final", TEST_ENTRY_SERIAL},
    {testChildrenVisibilityMutexBindsOnce, "Test child visibility mutex binds once", TEST_ENTRY_SERIAL},
    {testWindowsNoThrowCodeWriteFlushesInstructionCache, "Test Windows no-throw code write flushes instruction cache", TEST_ENTRY_SERIAL},
    {testMappedRecordAllocationFailureContainment, "Test mapped record allocation failure containment", TEST_ENTRY_SERIAL},
    {testBHashTableRehashFailurePreservesEntries, "Test BHashTable rehash failure preserves entries", TEST_ENTRY_SERIAL},
    {testMappedFilePageLoadRetriesAfterMutation, "Test mapped-file page load retries after mutation", TEST_ENTRY_SERIAL},
    {testMmapCacheAcquireDoesNotHoldMemoryLock, "Test mmap cache acquisition does not hold guest memory lock", TEST_ENTRY_SERIAL},
#ifndef BOXEDWINE_WASM_JIT
    {testExecutableFixedReplacementPreparationFailurePreservesState, "Test executable fixed replacement preparation failure preserves mapping and JIT", TEST_ENTRY_SERIAL},
#endif
    {testNativeHeapSmallFreeQueueFailureIsRetryable, "Test native heap small free queue failure is retryable", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_MULTI_THREADED
    {testNativeHeapConcurrentAllocFree, "Test native heap concurrent alloc and free", TEST_ENTRY_SERIAL},
    {testRamPageMetadataConcurrentGrowth, "Test RAM page metadata during concurrent growth", TEST_ENTRY_SERIAL},
#endif
    {testNativeMemoryOverlappingMappings, "Test overlapping native memory mappings", TEST_ENTRY_SERIAL},
    {testCachedPositionedReadUsesCheckedOffsetAndSeek, "Test cached positioned read uses checked offset and seek", TEST_ENTRY_SERIAL},
    {testFtruncateBackendLengthBoundaries, "Test ftruncate backend length boundaries", TEST_ENTRY_SERIAL},
    {testPrivateMappedWriteDoesNotChangePread, "Test private mapped write does not change pread", TEST_ENTRY_SERIAL},
    {testMemfdPwriteUpdatesResidentSharedMapping, "Test memfd pwrite updates resident shared mapping", TEST_ENTRY_SERIAL},
    {testMemfdPwriteRejectsUnrepresentableOffset, "Test memfd pwrite rejects unrepresentable offset", TEST_ENTRY_SERIAL},
    {testProcessVmReadvUsesRemoteFileMappingContext, "Test process_vm_readv uses remote file mapping context", TEST_ENTRY_SERIAL},
    {testReadDirectoryReturnsIsDir, "Test read on directory returns EISDIR", TEST_ENTRY_SERIAL},
    {testUtimensatPreservesAccessTimeInStat, "Test utimensat preserves access time in stat", TEST_ENTRY_SERIAL},
    {testFutimensPreservesAccessTimeInFstat, "Test futimens preserves access time in fstat", TEST_ENTRY_SERIAL},
    {testFutimensTime64SignExtendedSecondsPreservesAccessTimeInFstat, "Test futimens time64 sign-extended seconds in fstat", TEST_ENTRY_SERIAL},
    {testDirectoryReparseSidecarReplacedAfterRemoveAndRecreate, "Test directory reparse sidecar replacement after recreate", TEST_ENTRY_SERIAL},
    {testDotDotAfterDotResolvesToParentDirectory, "Test ./.. resolves to parent directory", TEST_ENTRY_SERIAL},
    {testLinuxPathResolutionSemantics, "Test Linux pathname resolution semantics", TEST_ENTRY_SERIAL},
    {testUtf8NamesSurviveNativeFilesystemReload, "Test UTF-8 file names survive native filesystem reload", TEST_ENTRY_SERIAL},
    {testLongNativeFilePaths, "Test native file paths beyond MAX_PATH", TEST_ENTRY_SERIAL},
    {testTrailingDotNamesCanBeUnlinked, "Test trailing-dot file names can be unlinked", TEST_ENTRY_SERIAL},
    {testDirectorySeekCanStoreOpaquePosition, "Test directory seek can store opaque position", TEST_ENTRY_SERIAL},
    {testInotifyReportsChildDirectoryCreate, "Test inotify reports child directory create", TEST_ENTRY_SERIAL},
    {testInotifyReportsChildFileCreate, "Test inotify reports child file create", TEST_ENTRY_SERIAL},
    {testInotifyReportsFileRenamePair, "Test inotify reports file rename pair", TEST_ENTRY_SERIAL},
    {testInotifyReportsRenameAtPair, "Test inotify reports renameat pair", TEST_ENTRY_SERIAL},
    {testInotifyReportsFchmodAttrib, "Test inotify reports fchmod attributes", TEST_ENTRY_SERIAL},
    {testInotifyReportsFileWriteModify, "Test inotify reports file write modification", TEST_ENTRY_SERIAL},
    {testInotifyReportsCrossDirectoryMoveSides, "Test inotify reports cross-directory move sides", TEST_ENTRY_SERIAL},
    {testInotifyReportsLinkCreate, "Test inotify reports hard-link creation", TEST_ENTRY_SERIAL},
    {testInotifyReportsUnlinkAtDelete, "Test inotify reports unlinkat deletion", TEST_ENTRY_SERIAL},
    {testInotifyFollowsWatchedSymlinkTarget, "Test inotify follows watched symlink target", TEST_ENTRY_SERIAL},
    {testInotifyPollReportsChildDirectoryDelete, "Test inotify poll reports child directory delete", TEST_ENTRY_SERIAL},
    {testInotifyAsyncSignalsSigioOnDelete, "Test inotify async signals SIGIO on delete", TEST_ENTRY_SERIAL},
    {testStartupArgsWineDllOverrides, "Test startup args Wine DLL overrides"},
    {testStartupArgsDefaultUtf8LocaleEnvironment, "Test startup args default UTF-8 locale environment"},
    {testStartupArgsLinearMemoryOption, "Test startup args linear-memory option", TEST_ENTRY_SERIAL},
    {testStartupArgsMouseSensitivity, "Test startup args mouse sensitivity", TEST_ENTRY_SERIAL},
    {testStartupArgsSafeMemoryOption, "Test startup args safe-memory option", TEST_ENTRY_SERIAL},
    {testStartupArgsAutomationAvailability, "Test startup args automation availability", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_LOCAL_SERVER
    {testServerEncodings, "Test local server SHA-1, base64 and WebSocket accept"},
    {testServerPngRoundTrip, "Test local server PNG round trip"},
    {testServerRequestParsing, "Test local server request parsing"},
    {testScreenCaptureComposite, "Test screen capture compositing", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_RECORDER
    {testRecorderWindowClipping, "Test recorder window clipping", TEST_ENTRY_SERIAL},
#endif
    {testAudioCaptureMix, "Test audio capture mixing", TEST_ENTRY_SERIAL},
    {testLocalServerEndToEnd, "Test local server end to end", TEST_ENTRY_SERIAL},
    {testStartupArgsLocalServerOption, "Test startup args local server option", TEST_ENTRY_SERIAL},
#endif
    {testCapturedMouseSensitivity, "Test captured mouse sensitivity and recentering"},
    {testX11RelativeMouseCoordinates, "Test relative mouse coordinates across clicks and warps"},
    {testX11RaisedTransientWindow, "Test raised transient window stacking"},
    {testSharedFutexUnmappedAddressReturnsEFAULT, "Test unmapped shared futex returns EFAULT"},
    {testFutexArgumentErrors, "Test futex argument errors"},
    {testMonotonicClockIgnoresWallTimeChanges, "Test guest CLOCK_MONOTONIC ignores wall clock changes"},
    {testFutexExpiredTimeoutsUseTheRequestedClock, "Test futex expired timeouts use the requested clock"},
    {testFutexTime64TimeoutReadsWholeTimespec, "Test futex time64 timeout reads the whole timespec"},
    {testFutexRealtimeDeadlineFollowsClockChanges, "Test realtime futex deadline follows clock changes", TEST_ENTRY_SERIAL},
    {testFutexLongTimeouts, "Test futex long timeouts stay finite", TEST_ENTRY_SERIAL},
    {testFutexWakeOpUpdatesSecondWord, "Test futex wake-op updates the second word"},
    {testFutexCmpRequeueChecksValue, "Test futex cmp-requeue checks the value"},
    {testRealtimeSignalsQueueEachInstance, "Test real-time signals queue each instance", TEST_ENTRY_SERIAL},
    {testStandardSignalKeepsFirstSiginfo, "Test standard signal keeps its first siginfo", TEST_ENTRY_SERIAL},
    {testProcessSignalWaitClearsProcessPending, "Test sigtimedwait clears a process-directed signal", TEST_ENTRY_SERIAL},
    {testSignalSenderIsTheCaller, "Test signal si_pid is the sender", TEST_ENTRY_SERIAL},
    {testSigtimedwaitTimeoutSurvivesReentry, "Test sigtimedwait timeout survives re-entry", TEST_ENTRY_SERIAL},
    {testSignalsWhileWaiterHoldsOneAreQueued, "Test signals queue while a sigtimedwait waiter holds one", TEST_ENTRY_SERIAL},
    {testProcessCpuTimeKeepsExitedThreads, "Test process CPU time keeps exited threads", TEST_ENTRY_SERIAL},
    {testSigqueueinfo, "Test rt_sigqueueinfo and rt_tgsigqueueinfo", TEST_ENTRY_SERIAL},
    {testSignalfdReadsQueuedSiginfo, "Test signalfd reads queued siginfo", TEST_ENTRY_SERIAL},
    {testClockIds, "Test clock_gettime and clock_getres clock ids", TEST_ENTRY_SERIAL},
    {testCpuClocks, "Test CPU-time clocks", TEST_ENTRY_SERIAL},
    {testClockNanosleepFlags, "Test clock_nanosleep flags and clocks", TEST_ENTRY_SERIAL},
    {testQueuedSelfSignalSyscalls, "Test queued self-signals preserve handler and return EIP", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_MULTI_THREADED
    {testFullSignalQueueWhileWaiting, "Test full signal queue does not interrupt a waiting thread", TEST_ENTRY_SERIAL},
#endif
    {testSigtimedwaitSyscalls, "Test sigtimedwait time32 and time64 wake on blocked SIGCHLD", TEST_ENTRY_SERIAL},
    {testSignalfdSelectsLayoutByCode, "Test signalfd selects queued and kernel siginfo layouts", TEST_ENTRY_SERIAL},
    {testClockSleepSignalFrame, "Test clock_nanosleep signal frames and remaining time", TEST_ENTRY_SERIAL},
    {testClockSleepRealtimeAdjustment, "Test clock_nanosleep follows realtime clock adjustments", TEST_ENTRY_SERIAL},
#ifdef BOXEDWINE_MULTI_THREADED
    {testTerminatingThreadDoesNotEnterFutexWait, "Test terminating thread does not enter futex wait"},
    {testFutexWakeReleasesWaiter, "Test futex wake releases a waiter", TEST_ENTRY_SERIAL},
    {testFutexConditionCacheOnExec, "Test futex condition reuse and release on exec", TEST_ENTRY_SERIAL},
    {testFutexWakeAfterMismatchedWait, "Test futex wake after a mismatched timed wait", TEST_ENTRY_SERIAL},
    {testFutexSysVSharedWake, "Test futex wake through System V aliases", TEST_ENTRY_SERIAL},
    {testFutexSharedMappingWake, "Test futex wake in a shared mapping", TEST_ENTRY_SERIAL},
    {testFutexBitsetSelectsWaiters, "Test futex bitset selects waiters", TEST_ENTRY_SERIAL},
    {testFutexWakeHandoffPreservesBitset, "Test futex wake handoff preserves the original bitset", TEST_ENTRY_SERIAL},
    {testInterruptedFutexWaitHandsOffWake, "Test interrupted futex wait hands off a simultaneous wake", TEST_ENTRY_SERIAL},
    {testFutexSynchronousSigquitDuringRegistration, "Test synchronous SIGQUIT during futex registration", TEST_ENTRY_SERIAL},
    {testFutexTerminationDuringRegistration, "Test termination during futex registration hands off a wake", TEST_ENTRY_SERIAL},
    {testFutexTerminationAtTimeout, "Test terminating futex waiter hands off a wake at timeout across CLONE_VM", TEST_ENTRY_SERIAL},
    {testFutexProcessSignalRegistration, "Test futex process signal during wait registration", TEST_ENTRY_SERIAL},
    {testFutexFatalProcessSignal, "Test fatal process signal with competing futex waiters", TEST_ENTRY_SERIAL},
    {testFutexFatalProcessSignalTgkill, "Test fatal process signal with concurrent tgkill", TEST_ENTRY_SERIAL},
    {testFutexRepeatedFatalProcessSignals, "Test repeated fatal process signals in futex waiters", TEST_ENTRY_SERIAL},
    {testFutexConsecutiveProcessSignals, "Test consecutive process signals after a futex wait", TEST_ENTRY_SERIAL},
    {testFutexProcessSignalTimeout, "Test process signal delivery at futex timeout", TEST_ENTRY_SERIAL},
    {testFutexProcessSignalWake, "Test futex wake during process signal frame construction", TEST_ENTRY_SERIAL},
    {testFutexSingleWaiterSignalWake, "Test futex signal and wake with a single waiter", TEST_ENTRY_SERIAL},
    {testFutexWakeHandoffExcludesLateWaiters, "Test futex wake handoff excludes late waiters", TEST_ENTRY_SERIAL},
    {testFutexChainedWakeHandoff, "Test chained futex handoff preserves the original wake cutoff", TEST_ENTRY_SERIAL},
    {testFutexRequeueMovesWaiters, "Test futex requeue moves waiters", TEST_ENTRY_SERIAL},
    {testFutexWakeOpWakesBothFutexes, "Test futex wake-op wakes both futexes", TEST_ENTRY_SERIAL},
    {testFutexNonPositiveWakeCountsWakeOne, "Test futex non-positive wake counts wake one waiter", TEST_ENTRY_SERIAL},
    {testFutexMonotonicWaitsIgnoreWallTimeChanges, "Test futex monotonic waits ignore wall clock changes", TEST_ENTRY_SERIAL},
    {testFutexMonotonicDeadlineWaits, "Test futex CLOCK_MONOTONIC deadline waits", TEST_ENTRY_SERIAL},
#else
    {testFutexWaitInSignalHandler, "Test futex waits in nested signal handlers", TEST_ENTRY_SERIAL},
    {testFutexSignalRedirect, "Test futex wait skipped by signal return", TEST_ENTRY_SERIAL},
    {testFutexSignalAfterWake, "Test futex signal delivery after a wake", TEST_ENTRY_SERIAL},
#endif
    {testFutexSignalRestart, "Test futex restart and interruption after signal delivery", TEST_ENTRY_SERIAL},
    {testFutexCloneVmWake, "Test futex wake across CLONE_VM processes", TEST_ENTRY_SERIAL},
    {testUnixSocketPollOutClearsPeerCondition, "Test Unix socket POLLOUT poll cleanup removes peer condition"},
    {testUnixSocketAcceptCompletesPendingConnect, "Test Unix socket accept completes pending connect"},
    {testUnixSocketConnectAfterEarlyAccept, "Test Unix socket connect after early accept", TEST_ENTRY_SERIAL},
    {testUnixSocketConnectAfterListenerClose, "Test Unix socket connect after listener close", TEST_ENTRY_SERIAL},
    {testUnixSocketSendmsgStreamPayloadCanBeRead, "Test Unix socket stream sendmsg payload can be read"},
    {testUnixSocketWritevInvalidSecondIovAfterZeroLengthFirstReturnsEfault, "Test Unix socket writev invalid second iov after zero-length first returns EFAULT"},
    {testUnixSocketWritevInvalidSecondIovDoesNotPartiallyWriteFirst, "Test Unix socket writev invalid second iov does not partially write first"},
    {testUnixSocketPendingConnectionsOnlyReadableForListeners, "Test Unix socket pending connections only make listeners readable"},
    {testSoftRingBufferConcurrentWritersPreserveData, "Test soft ring buffer concurrent writers preserve data"},
    {testPollRegistrationCanSignalParentCondition,
        "Test poll registration can signal parent condition", TEST_ENTRY_SERIAL},
    {testProcessCleanupReleasesDescriptorsOutsideFdLock,
        "Test process cleanup releases descriptors outside fd lock", TEST_ENTRY_SERIAL},
    {testNativeSocketSetOobInlineCanBeReadBack, "Test native socket SO_OOBINLINE can be read back", TEST_ENTRY_SERIAL},
    {testNativeSocketRecvmsgReceivesOobData, "Test native socket recvmsg receives OOB data", TEST_ENTRY_SERIAL},
    {testNativeSocketConnectCompletion, "Test native socket nonblocking connect completion", TEST_ENTRY_SERIAL},
    {testNativeSocketBlockingConnectDoesNotBlockPoll,
        "Test native socket blocking connect does not block zero-timeout poll", TEST_ENTRY_SERIAL},
    {testNativeDatagramSocketPollDoesNotReportHangup,
        "Test native datagram socket poll does not report hangup", TEST_ENTRY_SERIAL},
    {testNativeDatagramRecvmsgPeekScattersOnce,
        "Test native datagram recvmsg peek scatters once", TEST_ENTRY_SERIAL},
    {testNativeDatagramRecvmsgScattersSingleMessage,
        "Test native datagram recvmsg scatters one message", TEST_ENTRY_SERIAL},
    {testNativeDatagramRecvmsgReportsTruncation,
        "Test native datagram recvmsg reports truncation", TEST_ENTRY_SERIAL},
    {testNativeStreamRecvmsgZeroIovDoesNotConsumeData,
        "Test native stream zero-iov recvmsg does not consume data", TEST_ENTRY_SERIAL},
    {testNativeSocketBindUnavailableAddressReturnsEaddrnotavail,
        "Test native socket bind unavailable address returns EADDRNOTAVAIL", TEST_ENTRY_SERIAL},
#endif
    {testGuestWritePreservesPartialProgress, "Test guest write preserves partial progress"},
    {testReadOnlyCreatePreservesZipFile, "Test read-only create preserves ZIP file contents", TEST_ENTRY_SERIAL},
    {testZipRandomAccess, "Test ZIP random access and handle lifetime", TEST_ENTRY_SERIAL},
    {testZipEntryTimes, "Test ZIP entry times are UTC", TEST_ENTRY_SERIAL},
    {testDiscImageLayouts, "Test disc image layouts and CUE sheets beside BINs", TEST_ENTRY_SERIAL},
    {testIsoFilesAndDiscChanges, "Test ISO file types, seeks and disc changes", TEST_ENTRY_SERIAL},
    {testUdfFilesAndDiscChanges, "Test UDF mounts, Unicode and disc changes", TEST_ENTRY_SERIAL},
    {testUdfAllocationAndLargeFiles, "Test UDF fragmented, inline and large files", TEST_ENTRY_SERIAL},
    {testMalformedUdfImages, "Test malformed UDF image rejection", TEST_ENTRY_SERIAL},
    {testUdfSessionOffsets, "Test UDF data-session offsets and backup anchors", TEST_ENTRY_SERIAL},
    {testMalformedIsoDirectories, "Test malformed ISO directory rejection", TEST_ENTRY_SERIAL},
    {testStartupArgsCueBeforeFsInit, "Test CUE command line before filesystem initialization", TEST_ENTRY_SERIAL},
    {testStatxEmptyPathUsesOpenFile, "Test statx empty path uses open file identity", TEST_ENTRY_SERIAL},
    {testXInputValuatorLayout, "Test XInput valuator guest ABI layout"},
};

} // namespace

void failed(const char* msg, ...) {
    totalFails++;
}

struct TestRunArgs {
    size_t startEntry = 0;
    size_t requestedCount = 0;
    U32 workerCount = 0;
    bool fast = false;
    bool disableLinearMemory = false;
    bool safeMemory = true; // Test builds always default to ordered execution.
    U32 shardIndex = 0;
    U32 shardCount = 0;
    bool list = false;
    bool valid = true;
};

bool parseTestShardNumber(const char* text, U32& result) {
    if (*text < '0' || *text > '9') {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    unsigned long value = strtoul(text, &end, 10);
    if (errno == ERANGE || *end || value > UINT_MAX) {
        return false;
    }
    result = (U32)value;
    return true;
}

TestRunArgs parseTestRunArgs(int argc, char** argv) {
    TestRunArgs args;
    int positional = 0;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-shard")) {
            if (args.shardCount || i + 2 >= argc ||
                    !parseTestShardNumber(argv[i + 1], args.shardIndex) ||
                    !parseTestShardNumber(argv[i + 2], args.shardCount) ||
                    !args.shardCount || args.shardIndex >= args.shardCount) {
                args.valid = false;
                break;
            }
            i += 2;
            continue;
        }
        if (!strcmp(argv[i], "-list")) {
            args.list = true;
            continue;
        }
        if (!strcmp(argv[i], "-fast")) {
            args.fast = true;
            continue;
        }
        if (!strcmp(argv[i], "-disableLinearMemory")) {
            args.disableLinearMemory = true;
            continue;
        }
        if (!strcmp(argv[i], "-safe-memory")) {
            args.safeMemory = true;
            continue;
        }

        if (positional == 0) {
            args.startEntry = (size_t)strtoul(argv[i], nullptr, 0);
        } else if (positional == 1) {
            args.requestedCount = (size_t)strtoul(argv[i], nullptr, 0);
        } else if (positional == 2) {
            args.workerCount = (U32)strtoul(argv[i], nullptr, 0);
        }
        ++positional;
    }

    return args;
}

int runTestTests(size_t startEntry = 0, size_t requestedCount = 0, U32 workerCount = 0,
    bool fast = false, bool disableLinearMemory = false, U32 shardIndex = 0,
    U32 shardCount = 0, bool list = false) {
    size_t entryCount = sizeof(TEST_ENTRIES) / sizeof(TEST_ENTRIES[0]);
    totalFails = 0;
    testSetFastMode(fast);

    if (startEntry > entryCount) {
        startEntry = entryCount;
    }
    size_t runCount = entryCount - startEntry;
    if (requestedCount && requestedCount < runCount) {
        runCount = requestedCount;
    }

    const TestEntry* entries = TEST_ENTRIES + startEntry;
    std::vector<TestEntry> shardEntries;
    if (shardCount) {
        if (shardIndex >= shardCount || shardCount > runCount) {
            fprintf(stderr, "Invalid shard: index must be below count, and count must not exceed the selected test count.\n");
            return 2;
        }
        // Interleave expensive test families across batches. Each entry belongs
        // to exactly one shard, independently of how many workers are available.
        for (size_t i = shardIndex; i < runCount; i += shardCount) {
            shardEntries.push_back(entries[i]);
        }
        entries = shardEntries.data();
        runCount = shardEntries.size();
    }
    if (list) {
        for (size_t i = 0; i < runCount; ++i) {
            size_t index = startEntry + (shardCount ? shardIndex + i * shardCount : i);
            printf("TEST_ENTRY\t%zu\t%s\n", index, entries[i].name);
        }
        return 0;
    }

#if !defined(BOXEDWINE_MULTI_THREADED)
    workerCount = 1;
#elif defined(__EMSCRIPTEN__)
    if (workerCount != 1) {
        workerCount = 1;
    }
#else
    if (!workerCount) {
        workerCount = std::thread::hardware_concurrency();
    }
#endif
    if (!workerCount) {
        workerCount = 1;
    }
    if (workerCount > entryCount) {
        workerCount = (U32)entryCount;
    }
    
    printf("Running %zu Test tests with %d threads", runCount, workerCount);
    if (fast) {
        printf(" in fast mode");
    }
    if (startEntry || runCount != entryCount) {
        printf(" starting at %zu", startEntry);
    }
    if (shardCount) {
        printf(" (shard %u/%u)", shardIndex + 1, shardCount);
    }
    printf("\n");
    fflush(stdout);
    
    KSystem::startMicroCounter();
    KSystem::init(disableLinearMemory);
    KSystem::videoOption = VIDEO_NO_WINDOW;
    U32 startTime = KSystem::getMilliesSinceStart();
    testRunParallel(entries, runCount, workerCount);
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
    stopNativeSocketsThread();
#endif
    U32 stopTime = KSystem::getMilliesSinceStart();
    printf("%d tests FAILED in %ds\n", totalFails, (stopTime - startTime) / 1000);
    return totalFails != 0;
}

int runTestTestsFromArgs(int argc, char** argv) {
    TestRunArgs args = parseTestRunArgs(argc, argv);
    if (!args.valid) {
        fprintf(stderr, "Usage: tests [start [count [threads]]] [-fast] [-disableLinearMemory] [-safe-memory] [-shard index count] [-list]\nShard indexes start at zero.\n");
        return 2;
    }
#if defined(BOXEDWINE_WASM_JIT) && defined(BOXEDWINE_MULTI_THREADED)
    wasmJitInitMemoryOrdering(args.safeMemory);
#endif
    return runTestTests(args.startEntry, args.requestedCount, args.workerCount, args.fast,
        args.disableLinearMemory, args.shardIndex, args.shardCount, args.list);
}

#ifdef __MACH__
#if defined(__GNUC__)
#define BOXEDWINE_TEST_EXPORT __attribute__((visibility("default")))
#else
#define BOXEDWINE_TEST_EXPORT
#endif

extern "C" BOXEDWINE_TEST_EXPORT int runCpuTestsMac(void);
#if defined(__TEST) && defined(__APPLE__)
extern "C" int macOpenGLPbufferSmokeTest(void);
extern "C" BOXEDWINE_TEST_EXPORT __attribute__((used, retain)) int runMacOpenGLPbufferSmokeTest(void);

extern "C" BOXEDWINE_TEST_EXPORT __attribute__((used, retain)) int runMacOpenGLPbufferSmokeTest(void) {
    return macOpenGLPbufferSmokeTest();
}
#endif

extern "C" BOXEDWINE_TEST_EXPORT int runCpuTestsMac(void) {
    if (getenv("BOXEDWINE_TEST_LIST")) {
        return runTestTests(0, 0, 1, true, false, 0, 0, true);
    }
    const char* start = getenv("BOXEDWINE_TEST_START");
    const char* count = getenv("BOXEDWINE_TEST_COUNT");
    const char* threads = getenv("BOXEDWINE_TEST_THREADS");
    const char* fast = getenv("BOXEDWINE_TEST_FAST");
    const char* disableLinearMemory = getenv("BOXEDWINE_TEST_DISABLE_LINEAR_MEMORY");
    if (start || count || threads || fast || disableLinearMemory) {
        return runTestTests(
            start ? (size_t)strtoul(start, nullptr, 0) : 0,
            count ? (size_t)strtoul(count, nullptr, 0) : 0,
            threads ? (U32)strtoul(threads, nullptr, 0) : 0,
            fast && strcmp(fast, "0"),
            disableLinearMemory && strcmp(disableLinearMemory, "0"));
    }
    return runTestTests();
}

#undef BOXEDWINE_TEST_EXPORT
#else
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
int runSDLWakeTest();
#endif

int main(int argc, char** argv) {
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
    if (argc == 2 && !strcmp(argv[1], "-sdl-wake")) {
        return runSDLWakeTest();
    }
#endif
    return runTestTestsFromArgs(argc, argv);
}
#endif

#endif
