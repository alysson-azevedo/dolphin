/*
 * SPDX-FileCopyrightText: 2026 Alysson Azevedo
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphinviewcontainer.h"
#include "kitemviews/kfileitemmodel.h"
#include "testdir.h"
#include "testenvironment.h"
#include "views/dolphinview.h"

#include <KFileItem>
#include <KMessageWidget>

#include <QAction>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

class AiSearchVirtualViewTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        TestEnvironment::isolate();
    }

private Q_SLOTS:
    void init();
    void cleanup();

    void testModelLoadCustomItemsMultiFolder();
    void testModelLoadCustomItemsEmpty();
    void testDolphinViewShowAndClearCustomItems();
    void testContainerShowAndClearAiSearchResults();
    void testContainerEmptyAiSearchResults();
    void testContainerNavigationAndReloadClearAiSearch();

private:
    TestDir *m_testDir = nullptr;
    QUrl m_alphaFileUrl;
    QUrl m_betaDeepFileUrl;
    QUrl m_gammaFileUrl;
    QUrl m_subdirUrl;
};

void AiSearchVirtualViewTest::init()
{
    m_testDir = new TestDir();
    m_testDir->createFile(QStringLiteral("root1.txt"), QByteArrayLiteral("root1"));
    m_testDir->createFile(QStringLiteral("root2.txt"), QByteArrayLiteral("root2"));
    m_testDir->createFile(QStringLiteral("alpha/a.txt"), QByteArrayLiteral("alpha"));
    m_testDir->createFile(QStringLiteral("beta/deep/b.txt"), QByteArrayLiteral("beta-deep"));
    m_testDir->createFile(QStringLiteral("gamma/c.txt"), QByteArrayLiteral("gamma"));

    m_alphaFileUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/alpha/a.txt"));
    m_betaDeepFileUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/beta/deep/b.txt"));
    m_gammaFileUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/gamma/c.txt"));
    m_subdirUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/alpha"));
}

void AiSearchVirtualViewTest::cleanup()
{
    delete m_testDir;
    m_testDir = nullptr;
}

void AiSearchVirtualViewTest::testModelLoadCustomItemsMultiFolder()
{
    KFileItemModel model;
    QSignalSpy completedSpy(&model, &KFileItemModel::directoryLoadingCompleted);

    model.loadDirectory(m_testDir->url());
    QVERIFY(completedSpy.wait(5000));
    // Root contains: root1.txt, root2.txt, alpha, beta, gamma
    QCOMPARE(model.count(), 5);
    QVERIFY(!model.isShowingCustomItems());

    QSignalSpy startedSpy(&model, &KFileItemModel::directoryLoadingStarted);
    completedSpy.clear();

    KFileItemList customItems;
    customItems << KFileItem(m_alphaFileUrl) << KFileItem(m_betaDeepFileUrl) << KFileItem(m_gammaFileUrl)
                << KFileItem(m_alphaFileUrl) // duplicate should be ignored
                << KFileItem(); // null item should be ignored

    model.loadCustomItems(m_testDir->url(), customItems);

    QCOMPARE(startedSpy.count(), 1);
    QCOMPARE(completedSpy.count(), 1);
    QVERIFY(model.isShowingCustomItems());
    QCOMPARE(model.directory(), m_testDir->url());
    QCOMPARE(model.count(), 3);
    QVERIFY(model.index(m_alphaFileUrl) >= 0);
    QVERIFY(model.index(m_betaDeepFileUrl) >= 0);
    QVERIFY(model.index(m_gammaFileUrl) >= 0);
    QCOMPARE(model.fileItem(m_betaDeepFileUrl).url(), m_betaDeepFileUrl);

    // Loading the normal directory again must reset custom mode and restore all 5 root entries.
    completedSpy.clear();
    model.loadDirectory(m_testDir->url());
    QVERIFY(!model.isShowingCustomItems());
    QVERIFY(completedSpy.wait(5000));
    QCOMPARE(model.count(), 5);
}

void AiSearchVirtualViewTest::testModelLoadCustomItemsEmpty()
{
    KFileItemModel model;
    QSignalSpy completedSpy(&model, &KFileItemModel::directoryLoadingCompleted);

    model.loadDirectory(m_testDir->url());
    QVERIFY(completedSpy.wait(5000));
    QCOMPARE(model.count(), 5);

    completedSpy.clear();
    model.loadCustomItems(m_testDir->url(), KFileItemList());

    QCOMPARE(completedSpy.count(), 1);
    QVERIFY(model.isShowingCustomItems());
    QCOMPARE(model.count(), 0);

    // refreshDirectory() must also reset custom mode and restore normal entries.
    completedSpy.clear();
    model.refreshDirectory(m_testDir->url());
    QVERIFY(!model.isShowingCustomItems());
    QVERIFY(completedSpy.wait(5000));
    QCOMPARE(model.count(), 5);
}

void AiSearchVirtualViewTest::testDolphinViewShowAndClearCustomItems()
{
    DolphinView view(m_testDir->url(), nullptr);
    view.resize(400, 400);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QTRY_COMPARE(view.itemsCount(), 5);
    QVERIFY(!view.isShowingCustomItems());

    const QUrl missingUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/does-not-exist.txt"));
    view.showCustomItems(m_testDir->url(), {m_alphaFileUrl, m_betaDeepFileUrl, missingUrl});

    QVERIFY(view.isShowingCustomItems());
    QCOMPARE(view.itemsCount(), 2);

    const QList<QUrl> shownUrls = view.items().urlList();
    QVERIFY(shownUrls.contains(m_alphaFileUrl));
    QVERIFY(shownUrls.contains(m_betaDeepFileUrl));
    QVERIFY(!shownUrls.contains(missingUrl));

    // Empty custom items should clear the view without crashing.
    view.showCustomItems(m_testDir->url(), {});
    QVERIFY(view.isShowingCustomItems());
    QCOMPARE(view.itemsCount(), 0);

    // Clearing custom items restores the normal folder listing.
    view.clearCustomItems();
    QVERIFY(!view.isShowingCustomItems());
    QTRY_COMPARE(view.itemsCount(), 5);
}

void AiSearchVirtualViewTest::testContainerShowAndClearAiSearchResults()
{
    DolphinViewContainer container(m_testDir->url(), nullptr);
    container.resize(600, 400);
    container.show();
    QVERIFY(QTest::qWaitForWindowExposed(&container));
    QTRY_COMPARE(container.view()->itemsCount(), 5);
    QVERIFY(!container.isShowingAiSearchResults());

    auto *banner = container.findChild<KMessageWidget *>(QStringLiteral("aiSearchBanner"));
    QVERIFY(banner != nullptr);
    QVERIFY(banner->isHidden());

    container.showAiSearchResults(QStringLiteral("quarterly reports"), {m_alphaFileUrl, m_betaDeepFileUrl});

    QVERIFY(container.isShowingAiSearchResults());
    QCOMPARE(container.view()->itemsCount(), 2);
    QVERIFY(!banner->isHidden());
    QVERIFY(banner->text().contains(QStringLiteral("2")));
    QVERIFY(banner->text().contains(QStringLiteral("quarterly reports")));
    QVERIFY(!banner->actions().isEmpty());

    QSignalSpy clearedSpy(&container, &DolphinViewContainer::aiSearchResultsCleared);
    banner->actions().first()->trigger();

    QCOMPARE(clearedSpy.count(), 1);
    QVERIFY(!container.isShowingAiSearchResults());
    QVERIFY(banner->isHidden());
    QTRY_COMPARE(container.view()->itemsCount(), 5);
}

void AiSearchVirtualViewTest::testContainerEmptyAiSearchResults()
{
    DolphinViewContainer container(m_testDir->url(), nullptr);
    container.resize(600, 400);
    container.show();
    QVERIFY(QTest::qWaitForWindowExposed(&container));
    QTRY_COMPARE(container.view()->itemsCount(), 5);

    auto *banner = container.findChild<KMessageWidget *>(QStringLiteral("aiSearchBanner"));
    QVERIFY(banner != nullptr);

    container.showAiSearchResults(QStringLiteral("nonexistent query"), {});

    QVERIFY(container.isShowingAiSearchResults());
    QCOMPARE(container.view()->itemsCount(), 0);
    QVERIFY(!banner->isHidden());
    QVERIFY(banner->text().contains(QStringLiteral("nonexistent query")));
}

void AiSearchVirtualViewTest::testContainerNavigationAndReloadClearAiSearch()
{
    DolphinViewContainer container(m_testDir->url(), nullptr);
    container.resize(600, 400);
    container.show();
    QVERIFY(QTest::qWaitForWindowExposed(&container));
    QTRY_COMPARE(container.view()->itemsCount(), 5);

    auto *banner = container.findChild<KMessageWidget *>(QStringLiteral("aiSearchBanner"));
    QVERIFY(banner != nullptr);

    // 1. Navigating to another folder clears AI search results and hides the banner.
    container.showAiSearchResults(QStringLiteral("nested files"), {m_betaDeepFileUrl, m_gammaFileUrl});
    QVERIFY(container.isShowingAiSearchResults());
    QVERIFY(!banner->isHidden());

    QSignalSpy clearedSpy(&container, &DolphinViewContainer::aiSearchResultsCleared);
    container.setUrl(m_subdirUrl);

    QCOMPARE(clearedSpy.count(), 1);
    QVERIFY(!container.isShowingAiSearchResults());
    QVERIFY(banner->isHidden());
    QTRY_COMPARE(container.view()->itemsCount(), 1);
    QCOMPARE(container.view()->items().first().url(), m_alphaFileUrl);

    // 2. Reloading also clears AI search results and hides the banner.
    container.showAiSearchResults(QStringLiteral("gamma only"), {m_gammaFileUrl});
    QVERIFY(container.isShowingAiSearchResults());
    QVERIFY(!banner->isHidden());
    QCOMPARE(container.view()->itemsCount(), 1);
    QCOMPARE(container.view()->items().first().url(), m_gammaFileUrl);

    clearedSpy.clear();
    container.reload();

    QCOMPARE(clearedSpy.count(), 1);
    QVERIFY(!container.isShowingAiSearchResults());
    QVERIFY(banner->isHidden());
    QTRY_COMPARE(container.view()->itemsCount(), 1);
    QCOMPARE(container.view()->items().first().url(), m_alphaFileUrl);
}

QTEST_MAIN(AiSearchVirtualViewTest)

#include "aisearchvirtualviewtest.moc"
