// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The moq-ffi build check (TRF-29): the module registers MoQ only when moq_version() names the
// IETF Draft 18 build. The check is a pure function of the version string, so these tests need
// no DLL. The strings are the ones moq-ffi's builds report (moq_ffi/src/backend_moq.rs and
// backend_stub.rs, moq_version()).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQFfiVersionAcceptsDraft18Test, "Open3DBroadcast.Transport.MoQ.FfiVersion.AcceptsDraft18", O3DB_TEST_FLAGS)
bool FMoQFfiVersionAcceptsDraft18Test::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("The Draft 18 build is accepted"), MoQTesting::IsSupportedFfiVersion(TEXT("moq_ffi 0.1.0 (IETF Draft 18)")));

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	TestTrue(TEXT("The fake reports the build it models"), MoQTesting::IsSupportedFfiVersion(UTF8_TO_TCHAR(Fake->MakeApi()->Version())));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQFfiVersionRejectsOtherDraftsTest, "Open3DBroadcast.Transport.MoQ.FfiVersion.RejectsOtherDrafts", O3DB_TEST_FLAGS)
bool FMoQFfiVersionRejectsOtherDraftsTest::RunTest(const FString& Parameters)
{
	TestFalse(TEXT("The Draft 07 build is refused"), MoQTesting::IsSupportedFfiVersion(TEXT("moq_ffi 0.1.0 (IETF Draft 07)")));
	TestFalse(TEXT("The Draft 14 build is refused"), MoQTesting::IsSupportedFfiVersion(TEXT("moq_ffi 0.1.0 (IETF Draft 14)")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQFfiVersionRejectsStubAndEmptyTest, "Open3DBroadcast.Transport.MoQ.FfiVersion.RejectsStubAndEmpty", O3DB_TEST_FLAGS)
bool FMoQFfiVersionRejectsStubAndEmptyTest::RunTest(const FString& Parameters)
{
	TestFalse(TEXT("The stub build (no transport) is refused"), MoQTesting::IsSupportedFfiVersion(TEXT("moq_ffi 0.1.0 (stub)")));
	TestFalse(TEXT("An empty version (null moq_version) is refused"), MoQTesting::IsSupportedFfiVersion(FString()));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
