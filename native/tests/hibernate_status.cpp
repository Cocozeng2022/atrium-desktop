// Verifies hibernate capability classification, shared menu description, and status-to-notice feedback mapping.
#include "localization.h"
#include "shell/system_status.h"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace atrium;

static_assert(kRestartFlags == (EWX_REBOOT | EWX_ARSO));
static_assert(kShutdownFlags == (EWX_POWEROFF | EWX_ARSO));
static_assert((kRestartFlags & ~EWX_ARSO) == EWX_REBOOT);
static_assert((kShutdownFlags & ~EWX_ARSO) == EWX_POWEROFF);

struct LanguageScopeGuard {
    std::wstring previousTag = LanguageTag();

    LanguageScopeGuard() = default;
    ~LanguageScopeGuard() { SetLanguage(previousTag.empty() ? L"auto" : previousTag); }
    LanguageScopeGuard(const LanguageScopeGuard&) = delete;
    LanguageScopeGuard& operator=(const LanguageScopeGuard&) = delete;
};

void ExpectPowerNoticeTitle(PowerActionStatus status, const wchar_t* expectedTitle, const char* msg)
{
    const auto notice = BuildPowerActionNotice(PowerAction::Hibernate, status);
    if (!notice) {
        ADD_FAILURE() << msg;
        return;
    }
    EXPECT_EQ(notice->title, expectedTitle) << msg;
}

TEST(HibernateStatusTest, ClassifyCapability)
{
    SYSTEM_POWER_CAPABILITIES caps{};
    EXPECT_EQ(ClassifyHibernateCapability(false, caps), HibernateCapability::QueryFailed) << "query failure must classify as QueryFailed";

    caps.SystemS4 = FALSE;
    caps.HiberFilePresent = FALSE;
    EXPECT_EQ(ClassifyHibernateCapability(true, caps), HibernateCapability::Unsupported) << "SystemS4=FALSE must be Unsupported";

    caps.SystemS4 = TRUE;
    caps.HiberFilePresent = FALSE;
    EXPECT_EQ(ClassifyHibernateCapability(true, caps), HibernateCapability::NeedsEnable) << "SystemS4=TRUE, HiberFilePresent=FALSE must be NeedsEnable";

    caps.SystemS4 = TRUE;
    caps.HiberFilePresent = TRUE;
    caps.HiberFileType = 2;
    EXPECT_EQ(ClassifyHibernateCapability(true, caps), HibernateCapability::Direct) << "SystemS4=TRUE, HiberFilePresent=TRUE, HiberFileType=2 must be Direct";

    caps.SystemS4 = TRUE;
    caps.HiberFilePresent = TRUE;
    caps.HiberFileType = 1;
    EXPECT_EQ(ClassifyHibernateCapability(true, caps), HibernateCapability::NeedsEnable)
        << "SystemS4=TRUE, HiberFilePresent=TRUE, HiberFileType=1 (reduced) must be NeedsEnable";

    caps.SystemS4 = TRUE;
    caps.HiberFilePresent = TRUE;
    caps.HiberFileType = 0;
    EXPECT_EQ(ClassifyHibernateCapability(true, caps), HibernateCapability::NeedsEnable)
        << "SystemS4=TRUE, HiberFilePresent=TRUE, HiberFileType=0 (none) must be NeedsEnable";
}

TEST(HibernateStatusTest, DescribeMenu)
{
    const LanguageScopeGuard guard;
    SetLanguage(L"en");

    const HibernateMenuOption direct = DescribeHibernateMenu(HibernateCapability::Direct);
    EXPECT_TRUE(direct.visible && !direct.needsEnable && direct.label == L"Hibernate") << "Direct menu item must say Hibernate";

    const HibernateMenuOption enable = DescribeHibernateMenu(HibernateCapability::NeedsEnable);
    EXPECT_TRUE(enable.visible && enable.needsEnable && enable.label == L"Enable hibernation and hibernate")
        << "NeedsEnable menu item must say Enable hibernation and hibernate";

    const HibernateMenuOption unsupported = DescribeHibernateMenu(HibernateCapability::Unsupported);
    EXPECT_TRUE(!unsupported.visible && !unsupported.needsEnable) << "Unsupported must be hidden";

    const HibernateMenuOption failed = DescribeHibernateMenu(HibernateCapability::QueryFailed);
    EXPECT_TRUE(!failed.visible && !failed.needsEnable) << "QueryFailed must not offer enabling hibernation";
}

TEST(HibernateStatusTest, PowerActionNotices)
{
    const LanguageScopeGuard guard;
    SetLanguage(L"en");

    EXPECT_FALSE(BuildPowerActionNotice(PowerAction::Hibernate, PowerActionStatus::Ok).has_value()) << "Ok produces no failure notice";
    ExpectPowerNoticeTitle(PowerActionStatus::Cancelled, L"Hibernation cancelled", "Cancelled produces cancellation notice");
    ExpectPowerNoticeTitle(PowerActionStatus::EnableFailed, L"Could not enable hibernation", "EnableFailed produces enable failure notice");
    ExpectPowerNoticeTitle(PowerActionStatus::ElevationFailed, L"Could not enable hibernation", "ElevationFailed produces enable failure notice");
    ExpectPowerNoticeTitle(PowerActionStatus::HibernateFailed, L"Could not hibernate", "HibernateFailed produces hibernate failure notice");
}

} // namespace
