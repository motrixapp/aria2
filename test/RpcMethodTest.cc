#include "RpcMethod.h"

#include <cppunit/extensions/HelperMacros.h>
#include <climits>
#include <set>

#include "DownloadEngine.h"
#include "SelectEventPoll.h"
#include "Option.h"
#include "RequestGroupMan.h"
#include "RequestGroup.h"
#include "RpcMethodImpl.h"

#include <fstream>
#include "RpcCookie.h"
#include "CookieStorage.h"
#include "Cookie.h"
#include "OptionParser.h"
#include "OptionHandler.h"
#include "RpcRequest.h"
#include "RpcResponse.h"
#include "prefs.h"
#include "TestUtil.h"
#include "DownloadContext.h"
#include "FeatureConfig.h"
#include "util.h"
#include "array_fun.h"
#include "download_helper.h"
#include "FileEntry.h"
#include "File.h"
#include "RpcMethodFactory.h"
#ifdef HAVE_SQLITE3
#  include "Sqlite3BtProgressInfoFile.h"
#endif
#ifdef ENABLE_BITTORRENT
#  include "BtRegistry.h"
#  include "BtRuntime.h"
#  include "bittorrent_helper.h"
#endif // ENABLE_BITTORRENT
#ifdef HAVE_SQLITE3
#  include <sqlite3.h>
#  include "DownloadResult.h"
#  include "GroupId.h"
#  include "DlAbortEx.h"
#  include "Sqlite3DownloadResultRepository.h"
#  include "Sqlite3PersistenceStore.h"
#  include "Sqlite3SessionStore.h"
#  include "error_code.h"
#endif // HAVE_SQLITE3

namespace aria2 {

namespace rpc {

class RpcMethodTest : public CppUnit::TestFixture {

  CPPUNIT_TEST_SUITE(RpcMethodTest);
  CPPUNIT_TEST(testAuthorize);
  CPPUNIT_TEST(testAddUri);
  CPPUNIT_TEST(testTaskCookies);
  CPPUNIT_TEST(testAddUri_acceptsJsonBoolOption);
  CPPUNIT_TEST(testAddUri_withoutUri);
  CPPUNIT_TEST(testAddUri_notUri);
  CPPUNIT_TEST(testAddUri_withBadOption);
  CPPUNIT_TEST(testAddUri_withPosition);
  CPPUNIT_TEST(testAddUri_withBadPosition);
#ifdef ENABLE_BITTORRENT
  CPPUNIT_TEST(testAddTorrent);
  CPPUNIT_TEST(testAddTorrent_withoutTorrent);
  CPPUNIT_TEST(testAddTorrent_notBase64Torrent);
  CPPUNIT_TEST(testAddTorrent_withPosition);
#endif // ENABLE_BITTORRENT
#ifdef ENABLE_METALINK
  CPPUNIT_TEST(testAddMetalink);
  CPPUNIT_TEST(testAddMetalink_withoutMetalink);
  CPPUNIT_TEST(testAddMetalink_notBase64Metalink);
  CPPUNIT_TEST(testAddMetalink_withPosition);
#endif // ENABLE_METALINK
  CPPUNIT_TEST(testGetOption);
  CPPUNIT_TEST(testChangeOption);
  CPPUNIT_TEST(testChangeOption_withBadOption);
  CPPUNIT_TEST(testChangeOption_withNotAllowedOption);
  CPPUNIT_TEST(testChangeOption_withoutGid);
  CPPUNIT_TEST(testChangeGlobalOption);
  CPPUNIT_TEST(testChangeGlobalOption_withBadOption);
  CPPUNIT_TEST(testChangeGlobalOption_withNotAllowedOption);
  CPPUNIT_TEST(testTellStatus_withoutGid);
  CPPUNIT_TEST(testTellWaiting);
  CPPUNIT_TEST(testTellWaiting_fail);
  CPPUNIT_TEST(testGetVersion);
  CPPUNIT_TEST(testNoSuchMethod);
  CPPUNIT_TEST(testGatherStoppedDownload);
#ifdef ENABLE_BITTORRENT
  CPPUNIT_TEST(testGatherStoppedDownload_bt);
#endif // ENABLE_BITTORRENT
  CPPUNIT_TEST(testGatherProgressCommon);
#ifdef ENABLE_BITTORRENT
  CPPUNIT_TEST(testGatherBitTorrentMetadata);
#endif // ENABLE_BITTORRENT
  CPPUNIT_TEST(testChangePosition);
  CPPUNIT_TEST(testChangePosition_fail);
  CPPUNIT_TEST(testGetSessionInfo);
  CPPUNIT_TEST(testChangeUri);
  CPPUNIT_TEST(testChangeUri_fail);
  CPPUNIT_TEST(testPause);
  CPPUNIT_TEST(testSystemMulticall);
  CPPUNIT_TEST(testSystemMulticall_fail);
  CPPUNIT_TEST(testSystemListMethods);
  CPPUNIT_TEST(testSystemListNotifications);
  CPPUNIT_TEST(testGetCheckpointStatusControlFile);
  CPPUNIT_TEST(testGetCheckpointStatusRejectsMissingPath);
#ifdef HAVE_SQLITE3
  CPPUNIT_TEST(testGetCheckpointStatusSqlite3);
  CPPUNIT_TEST(testCheckpointLookupWindowsSemantics);
  CPPUNIT_TEST(testSystemListMethodsExcludesSqlite3WhenDisabled);
  CPPUNIT_TEST(testSaveSessionRpcWritesBothBackends);
  CPPUNIT_TEST(testChangeOptionPersistsToDb);
  CPPUNIT_TEST(testChangePositionPersistsOrder);
  CPPUNIT_TEST(testAddUriPersistsTaskRow);
  CPPUNIT_TEST(testTellStoppedUniqueHistory);
  CPPUNIT_TEST(testTellStoppedReadsBeyondMemoryCache);
  CPPUNIT_TEST(testTellStoppedAfterCascadedAddDownloadResult);
  CPPUNIT_TEST(testGetDownloadResultCount);
  CPPUNIT_TEST(testSearchByPathLikeAndStatus);
  CPPUNIT_TEST(testExportSessionWritesSerializerOutput);
  CPPUNIT_TEST(testRequeueViaSerializedText);
  CPPUNIT_TEST(testRequeueFailsWhenNothingAvailable);
  CPPUNIT_TEST(testRequeueViaSourceUri);
  CPPUNIT_TEST(testRemoveDownloadResultPurgesHistoricalGid);
  CPPUNIT_TEST(testRemoveDownloadResultAbsentGidReportsNotFound);
  CPPUNIT_TEST(testRemoveDownloadResultStoreFailureIsNotNotFound);
#endif // HAVE_SQLITE3
  CPPUNIT_TEST_SUITE_END();

private:
  std::shared_ptr<DownloadEngine> e_;
  std::shared_ptr<Option> option_;

public:
  void setUp()
  {
    option_ = std::make_shared<Option>();
    option_->put(PREF_DIR, A2_TEST_OUT_DIR "/aria2_RpcMethodTest");
    option_->put(PREF_PIECE_LENGTH, "1048576");
    option_->put(PREF_MAX_DOWNLOAD_RESULT, "10");
    File(option_->get(PREF_DIR)).mkdirs();
    e_ = make_unique<DownloadEngine>(make_unique<SelectEventPoll>());
    e_->setOption(option_.get());
    e_->setRequestGroupMan(make_unique<RequestGroupMan>(
        std::vector<std::shared_ptr<RequestGroup>>{}, 1, option_.get()));
  }

  void testAuthorize();
  void testAddUri();
  void testTaskCookies();
  void testAddUri_acceptsJsonBoolOption();
  void testAddUri_withoutUri();
  void testAddUri_notUri();
  void testAddUri_withBadOption();
  void testAddUri_withPosition();
  void testAddUri_withBadPosition();
#ifdef ENABLE_BITTORRENT
  void testAddTorrent();
  void testAddTorrent_withoutTorrent();
  void testAddTorrent_notBase64Torrent();
  void testAddTorrent_withPosition();
#endif // ENABLE_BITTORRENT
#ifdef ENABLE_METALINK
  void testAddMetalink();
  void testAddMetalink_withoutMetalink();
  void testAddMetalink_notBase64Metalink();
  void testAddMetalink_withPosition();
#endif // ENABLE_METALINK
  void testGetOption();
  void testChangeOption();
  void testChangeOption_withBadOption();
  void testChangeOption_withNotAllowedOption();
  void testChangeOption_withoutGid();
  void testChangeGlobalOption();
  void testChangeGlobalOption_withBadOption();
  void testChangeGlobalOption_withNotAllowedOption();
  void testTellStatus_withoutGid();
  void testTellWaiting();
  void testTellWaiting_fail();
  void testGetVersion();
  void testNoSuchMethod();
  void testGatherStoppedDownload();
#ifdef ENABLE_BITTORRENT
  void testGatherStoppedDownload_bt();
#endif // ENABLE_BITTORRENT
  void testGatherProgressCommon();
#ifdef ENABLE_BITTORRENT
  void testGatherBitTorrentMetadata();
#endif // ENABLE_BITTORRENT
  void testChangePosition();
  void testChangePosition_fail();
  void testGetSessionInfo();
  void testChangeUri();
  void testChangeUri_fail();
  void testPause();
  void testSystemMulticall();
  void testSystemMulticall_fail();
  void testSystemListMethods();
  void testSystemListNotifications();
  void testGetCheckpointStatusControlFile();
  void testGetCheckpointStatusRejectsMissingPath();
#ifdef HAVE_SQLITE3
  void testGetCheckpointStatusSqlite3();
  void testCheckpointLookupWindowsSemantics();
#endif // HAVE_SQLITE3
#ifdef HAVE_SQLITE3
  void testSystemListMethodsExcludesSqlite3WhenDisabled();
  void testSaveSessionRpcWritesBothBackends();
  void testChangeOptionPersistsToDb();
  void testChangePositionPersistsOrder();
  void testAddUriPersistsTaskRow();
  void testTellStoppedUniqueHistory();
  void testTellStoppedReadsBeyondMemoryCache();
  void testTellStoppedAfterCascadedAddDownloadResult();
  void testGetDownloadResultCount();
  void testSearchByPathLikeAndStatus();
  void testExportSessionWritesSerializerOutput();
  void testRequeueViaSerializedText();
  void testRequeueFailsWhenNothingAvailable();
  void testRequeueViaSourceUri();
  void testRemoveDownloadResultPurgesHistoricalGid();
  void testRemoveDownloadResultAbsentGidReportsNotFound();
  void testRemoveDownloadResultStoreFailureIsNotNotFound();
#endif // HAVE_SQLITE3
};

CPPUNIT_TEST_SUITE_REGISTRATION(RpcMethodTest);

namespace {
std::string getString(const Dict* dict, const std::string& key)
{
  return downcast<String>(dict->get(key))->s();
}
} // namespace

namespace {
RpcRequest createReq(std::string methodName)
{
  return {std::move(methodName), List::g()};
}
} // namespace

void RpcMethodTest::testAuthorize()
{
  // Select RPC method which takes non-string parameter to make sure
  // that token: prefixed parameter is stripped before the call.
  TellActiveRpcMethod m;
  // no secret token set and no token: prefixed parameter is given
  {
    auto req = createReq(TellActiveRpcMethod::getMethodName());
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  // no secret token set and token: prefixed parameter is given
  {
    auto req = createReq(GetVersionRpcMethod::getMethodName());
    req.params->append("token:foo");
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  e_->getOption()->put(PREF_RPC_SECRET, "foo");
  // secret token set and no token: prefixed parameter is given
  {
    auto req = createReq(GetVersionRpcMethod::getMethodName());
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(1, res.code);
  }
  // secret token set and token: prefixed parameter is given
  {
    auto req = createReq(GetVersionRpcMethod::getMethodName());
    req.params->append("token:foo");
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  // secret token set and bad token: prefixed parameter is given
  {
    auto req = createReq(GetVersionRpcMethod::getMethodName());
    req.params->append("token:foo2");
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(1, res.code);
  }
}

void RpcMethodTest::testAddUri()
{
  AddUriRpcMethod m;
  {
    auto req = createReq(AddUriRpcMethod::getMethodName());
    auto urisParam = List::g();
    urisParam->append("http://localhost/");
    req.params->append(std::move(urisParam));
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    const RequestGroupList& rgs = e_->getRequestGroupMan()->getReservedGroups();
    CPPUNIT_ASSERT_EQUAL((size_t)1, rgs.size());
    CPPUNIT_ASSERT_EQUAL(std::string("http://localhost/"),
                         (*rgs.begin())
                             ->getDownloadContext()
                             ->getFirstFileEntry()
                             ->getRemainingUris()
                             .front());
  }
  {
    auto req = createReq(AddUriRpcMethod::getMethodName());
    auto urisParam = List::g();
    urisParam->append("http://localhost/");
    req.params->append(std::move(urisParam));
    // with options
    auto opt = Dict::g();
    opt->put(PREF_DIR->k, "/sink");
    req.params->append(std::move(opt));
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    a2_gid_t gid;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(gid, downcast<String>(res.param)->s().c_str()));
    CPPUNIT_ASSERT_EQUAL(std::string("/sink"),
                         findReservedGroup(e_->getRequestGroupMan().get(), gid)
                             ->getOption()
                             ->get(PREF_DIR));
  }
}

void RpcMethodTest::testAddUri_acceptsJsonBoolOption()
{
  option_->put(PREF_ENABLE_RPC, A2_V_TRUE);

  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam = List::g();
  urisParam->append("http://localhost/");
  req.params->append(std::move(urisParam));
  auto opt = Dict::g();
  opt->put(PREF_PAUSE->k, Bool::gTrue());
  req.params->append(std::move(opt));

  auto res = m.execute(std::move(req), e_.get());

  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const RequestGroupList& rgs = e_->getRequestGroupMan()->getReservedGroups();
  CPPUNIT_ASSERT_EQUAL((size_t)1, rgs.size());
  CPPUNIT_ASSERT((*rgs.begin())->isPauseRequested());
}

void RpcMethodTest::testAddUri_withoutUri()
{
  AddUriRpcMethod m;
  auto res = m.execute(createReq(AddUriRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddUri_notUri()
{
  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam = List::g();
  urisParam->append("not uri");
  req.params->append(std::move(urisParam));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddUri_withBadOption()
{
  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam = List::g();
  urisParam->append("http://localhost");
  req.params->append(std::move(urisParam));
  auto opt = Dict::g();
  opt->put(PREF_FILE_ALLOCATION->k, "badvalue");
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddUri_withPosition()
{
  AddUriRpcMethod m;
  auto req1 = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam1 = List::g();
  urisParam1->append("http://uri1");
  req1.params->append(std::move(urisParam1));
  auto res1 = m.execute(std::move(req1), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res1.code);

  auto req2 = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam2 = List::g();
  urisParam2->append("http://uri2");
  req2.params->append(std::move(urisParam2));
  req2.params->append(Dict::g());
  req2.params->append(Integer::g(0));
  m.execute(std::move(req2), e_.get());

  std::string uri = getReservedGroup(e_->getRequestGroupMan().get(), 0)
                        ->getDownloadContext()
                        ->getFirstFileEntry()
                        ->getRemainingUris()[0];

  CPPUNIT_ASSERT_EQUAL(std::string("http://uri2"), uri);
}

void RpcMethodTest::testAddUri_withBadPosition()
{
  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam = List::g();
  urisParam->append("http://localhost/");
  req.params->append(std::move(urisParam));
  req.params->append(Dict::g());
  req.params->append(Integer::g(-1));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

#ifdef ENABLE_BITTORRENT
namespace {
RpcRequest createAddTorrentReq()
{
  auto req = createReq(AddTorrentRpcMethod::getMethodName());
  req.params->append(readFile(A2_TEST_DIR "/single.torrent"));
  auto uris = List::g();
  uris->append("http://localhost/aria2-0.8.2.tar.bz2");
  req.params->append(std::move(uris));
  return req;
}
} // namespace

void RpcMethodTest::testAddTorrent()
{
  File(e_->getOption()->get(PREF_DIR) +
       "/0a3893293e27ac0490424c06de4d09242215f0a6.torrent")
      .remove();
  AddTorrentRpcMethod m;
  {
    // Saving upload metadata is disabled by option.
    auto res = m.execute(createAddTorrentReq(), e_.get());
    CPPUNIT_ASSERT(!File(e_->getOption()->get(PREF_DIR) +
                         "/0a3893293e27ac0490424c06de4d09242215f0a6.torrent")
                        .exists());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    CPPUNIT_ASSERT_EQUAL(sizeof(a2_gid_t) * 2,
                         downcast<String>(res.param)->s().size());
  }
  e_->getOption()->put(PREF_RPC_SAVE_UPLOAD_METADATA, A2_V_TRUE);
  {
    auto res = m.execute(createAddTorrentReq(), e_.get());
    CPPUNIT_ASSERT(File(e_->getOption()->get(PREF_DIR) +
                        "/0a3893293e27ac0490424c06de4d09242215f0a6.torrent")
                       .exists());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    a2_gid_t gid;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(gid, downcast<String>(res.param)->s().c_str()));

    auto group = findReservedGroup(e_->getRequestGroupMan().get(), gid);
    CPPUNIT_ASSERT(group);
    CPPUNIT_ASSERT_EQUAL(e_->getOption()->get(PREF_DIR) +
                             "/aria2-0.8.2.tar.bz2",
                         group->getFirstFilePath());
    CPPUNIT_ASSERT_EQUAL((size_t)1, group->getDownloadContext()
                                        ->getFirstFileEntry()
                                        ->getRemainingUris()
                                        .size());
    CPPUNIT_ASSERT_EQUAL(std::string("http://localhost/aria2-0.8.2.tar.bz2"),
                         group->getDownloadContext()
                             ->getFirstFileEntry()
                             ->getRemainingUris()[0]);
  }
  {
    auto req = createAddTorrentReq();
    // with options
    std::string dir = A2_TEST_OUT_DIR "/aria2_RpcMethodTest_testAddTorrent";
    File(dir).mkdirs();
    auto opt = Dict::g();
    opt->put(PREF_DIR->k, dir);
    File(dir + "/0a3893293e27ac0490424c06de4d09242215f0a6.torrent").remove();
    req.params->append(std::move(opt));

    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    a2_gid_t gid;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(gid, downcast<String>(res.param)->s().c_str()));
    CPPUNIT_ASSERT_EQUAL(dir + "/aria2-0.8.2.tar.bz2",
                         findReservedGroup(e_->getRequestGroupMan().get(), gid)
                             ->getFirstFilePath());
    CPPUNIT_ASSERT(
        File(dir + "/0a3893293e27ac0490424c06de4d09242215f0a6.torrent")
            .exists());
  }
}

void RpcMethodTest::testAddTorrent_withoutTorrent()
{
  AddTorrentRpcMethod m;
  auto res =
      m.execute(createReq(AddTorrentRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddTorrent_notBase64Torrent()
{
  AddTorrentRpcMethod m;
  auto req = createReq(AddTorrentRpcMethod::getMethodName());
  req.params->append("not torrent");
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddTorrent_withPosition()
{
  AddTorrentRpcMethod m;
  auto req1 = createReq(AddTorrentRpcMethod::getMethodName());
  req1.params->append(readFile(A2_TEST_DIR "/test.torrent"));
  req1.params->append(List::g());
  req1.params->append(Dict::g());
  auto res1 = m.execute(std::move(req1), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res1.code);

  auto req2 = createReq(AddTorrentRpcMethod::getMethodName());
  req2.params->append(readFile(A2_TEST_DIR "/single.torrent"));
  req2.params->append(List::g());
  req2.params->append(Dict::g());
  req2.params->append(Integer::g(0));
  m.execute(std::move(req2), e_.get());

  CPPUNIT_ASSERT_EQUAL((size_t)1,
                       getReservedGroup(e_->getRequestGroupMan().get(), 0)
                           ->getDownloadContext()
                           ->getFileEntries()
                           .size());
}

#endif // ENABLE_BITTORRENT

#ifdef ENABLE_METALINK
namespace {
RpcRequest createAddMetalinkReq()
{
  auto req = createReq(AddMetalinkRpcMethod::getMethodName());
  req.params->append(readFile(A2_TEST_DIR "/2files.metalink"));
  return req;
}
} // namespace

void RpcMethodTest::testAddMetalink()
{
  File(e_->getOption()->get(PREF_DIR) +
       "/c908634fbc257fd56f0114912c2772aeeb4064f4.meta4")
      .remove();
  AddMetalinkRpcMethod m;
  {
    // Saving upload metadata is disabled by option.
    auto res = m.execute(createAddMetalinkReq(), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    const List* resParams = downcast<List>(res.param);
    CPPUNIT_ASSERT_EQUAL((size_t)2, resParams->size());
    a2_gid_t gid1, gid2;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(
               gid1, downcast<String>(resParams->get(0))->s().c_str()));
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(
               gid2, downcast<String>(resParams->get(1))->s().c_str()));
    CPPUNIT_ASSERT(!File(e_->getOption()->get(PREF_DIR) +
                         "/c908634fbc257fd56f0114912c2772aeeb4064f4.meta4")
                        .exists());
  }
  e_->getOption()->put(PREF_RPC_SAVE_UPLOAD_METADATA, A2_V_TRUE);
  {
    auto res = m.execute(createAddMetalinkReq(), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    const List* resParams = downcast<List>(res.param);
    CPPUNIT_ASSERT_EQUAL((size_t)2, resParams->size());
    a2_gid_t gid3, gid4;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(
               gid3, downcast<String>(resParams->get(0))->s().c_str()));
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(
               gid4, downcast<String>(resParams->get(1))->s().c_str()));
    CPPUNIT_ASSERT(File(e_->getOption()->get(PREF_DIR) +
                        "/c908634fbc257fd56f0114912c2772aeeb4064f4.meta4")
                       .exists());

    auto tar = findReservedGroup(e_->getRequestGroupMan().get(), gid3);
    CPPUNIT_ASSERT(tar);
    CPPUNIT_ASSERT_EQUAL(e_->getOption()->get(PREF_DIR) +
                             "/aria2-5.0.0.tar.bz2",
                         tar->getFirstFilePath());
    auto deb = findReservedGroup(e_->getRequestGroupMan().get(), gid4);
    CPPUNIT_ASSERT(deb);
    CPPUNIT_ASSERT_EQUAL(e_->getOption()->get(PREF_DIR) + "/aria2-5.0.0.deb",
                         deb->getFirstFilePath());
  }
  {
    auto req = createAddMetalinkReq();
    // with options
    std::string dir = A2_TEST_OUT_DIR "/aria2_RpcMethodTest_testAddMetalink";
    File(dir).mkdirs();
    auto opt = Dict::g();
    opt->put(PREF_DIR->k, dir);
    File(dir + "/c908634fbc257fd56f0114912c2772aeeb4064f4.meta4").remove();
    req.params->append(std::move(opt));

    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
    const List* resParams = downcast<List>(res.param);
    CPPUNIT_ASSERT_EQUAL((size_t)2, resParams->size());
    a2_gid_t gid5;
    CPPUNIT_ASSERT_EQUAL(
        0, GroupId::toNumericId(
               gid5, downcast<String>(resParams->get(0))->s().c_str()));
    CPPUNIT_ASSERT_EQUAL(dir + "/aria2-5.0.0.tar.bz2",
                         findReservedGroup(e_->getRequestGroupMan().get(), gid5)
                             ->getFirstFilePath());
    CPPUNIT_ASSERT(
        File(dir + "/c908634fbc257fd56f0114912c2772aeeb4064f4.meta4").exists());
  }
}

void RpcMethodTest::testAddMetalink_withoutMetalink()
{
  AddMetalinkRpcMethod m;
  auto res =
      m.execute(createReq(AddMetalinkRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddMetalink_notBase64Metalink()
{
  AddMetalinkRpcMethod m;
  auto req = createReq(AddMetalinkRpcMethod::getMethodName());
  req.params->append("not metalink");
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testAddMetalink_withPosition()
{
  AddUriRpcMethod m1;
  auto req1 = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam1 = List::g();
  urisParam1->append("http://uri");
  req1.params->append(std::move(urisParam1));
  auto res1 = m1.execute(std::move(req1), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res1.code);

  AddMetalinkRpcMethod m2;
  auto req2 = createReq(AddMetalinkRpcMethod::getMethodName());
  req2.params->append(readFile(A2_TEST_DIR "/2files.metalink"));
  req2.params->append(Dict::g());
  req2.params->append(Integer::g(0));
  auto res2 = m2.execute(std::move(req2), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res2.code);

  CPPUNIT_ASSERT_EQUAL(
      e_->getOption()->get(PREF_DIR) + "/aria2-5.0.0.tar.bz2",
      getReservedGroup(e_->getRequestGroupMan().get(), 0)->getFirstFilePath());
}

#endif // ENABLE_METALINK

void RpcMethodTest::testGetOption()
{
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  group->getOption()->put(PREF_DIR, "alpha");
  e_->getRequestGroupMan()->addReservedGroup(group);
  auto dr = createDownloadResult(error_code::FINISHED, "http://host/fin");
  dr->option->put(PREF_DIR, "bravo");
  e_->getRequestGroupMan()->addDownloadResult(dr);

  GetOptionRpcMethod m;
  auto req = createReq(GetOptionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(group->getGID()));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const Dict* resopt = downcast<Dict>(res.param);
  CPPUNIT_ASSERT_EQUAL(std::string("alpha"),
                       downcast<String>(resopt->get(PREF_DIR->k))->s());

  req = createReq(GetOptionRpcMethod::getMethodName());
  req.params->append(dr->gid->toHex());
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resopt = downcast<Dict>(res.param);
  CPPUNIT_ASSERT_EQUAL(std::string("bravo"),
                       downcast<String>(resopt->get(PREF_DIR->k))->s());
  // Invalid GID
  req = createReq(GetOptionRpcMethod::getMethodName());
  req.params->append(GroupId::create()->toHex());
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testChangeOption()
{
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  e_->getRequestGroupMan()->addReservedGroup(group);

  ChangeOptionRpcMethod m;
  auto req = createReq(ChangeOptionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(group->getGID()));
  auto opt = Dict::g();
  opt->put(PREF_MAX_DOWNLOAD_LIMIT->k, "100K");
  opt->put(PREF_MAX_HTTP_REDIRECT->k, "0");
#ifdef ENABLE_BITTORRENT
  opt->put(PREF_BT_MAX_PEERS->k, "100");
  opt->put(PREF_BT_REQUEST_PEER_SPEED_LIMIT->k, "300K");
  opt->put(PREF_MAX_UPLOAD_LIMIT->k, "50K");

  {
    auto btObject = make_unique<BtObject>();
    btObject->btRuntime = std::make_shared<BtRuntime>();
    e_->getBtRegistry()->put(group->getGID(), std::move(btObject));
  }
#endif // ENABLE_BITTORRENT
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());

  auto option = group->getOption();

  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL((int)100_k, group->getMaxDownloadSpeedLimit());
  CPPUNIT_ASSERT_EQUAL(std::string("0"), option->get(PREF_MAX_HTTP_REDIRECT));
  CPPUNIT_ASSERT_EQUAL(std::string("102400"),
                       option->get(PREF_MAX_DOWNLOAD_LIMIT));
#ifdef ENABLE_BITTORRENT
  CPPUNIT_ASSERT_EQUAL(std::string("307200"),
                       option->get(PREF_BT_REQUEST_PEER_SPEED_LIMIT));

  CPPUNIT_ASSERT_EQUAL(std::string("100"), option->get(PREF_BT_MAX_PEERS));
  CPPUNIT_ASSERT_EQUAL(
      100, e_->getBtRegistry()->get(group->getGID())->btRuntime->getMaxPeers());

  CPPUNIT_ASSERT_EQUAL((int)50_k, group->getMaxUploadSpeedLimit());
  CPPUNIT_ASSERT_EQUAL(std::string("51200"),
                       option->get(PREF_MAX_UPLOAD_LIMIT));
#endif // ENABLE_BITTORRENT
}

void RpcMethodTest::testChangeOption_withBadOption()
{
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  e_->getRequestGroupMan()->addReservedGroup(group);

  ChangeOptionRpcMethod m;
  auto req = createReq(ChangeOptionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(group->getGID()));
  auto opt = Dict::g();
  opt->put(PREF_MAX_DOWNLOAD_LIMIT->k, "badvalue");
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testChangeOption_withNotAllowedOption()
{
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  e_->getRequestGroupMan()->addReservedGroup(group);

  ChangeOptionRpcMethod m;
  auto req = createReq(ChangeOptionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(group->getGID()));
  auto opt = Dict::g();
  opt->put(PREF_MAX_OVERALL_DOWNLOAD_LIMIT->k, "100K");
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());
  // The unacceptable options are just ignored.
  CPPUNIT_ASSERT_EQUAL(0, res.code);
}

void RpcMethodTest::testChangeOption_withoutGid()
{
  ChangeOptionRpcMethod m;
  auto res =
      m.execute(createReq(ChangeOptionRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testChangeGlobalOption()
{
  ChangeGlobalOptionRpcMethod m;
  auto req = createReq(ChangeGlobalOptionRpcMethod::getMethodName());
  auto opt = Dict::g();
  opt->put(PREF_MAX_OVERALL_DOWNLOAD_LIMIT->k, "100K");
  opt->put(PREF_MAX_CONNECTION_PER_SERVER->k, "1024");
#ifdef ENABLE_BITTORRENT
  opt->put(PREF_MAX_OVERALL_UPLOAD_LIMIT->k, "50K");
#endif // ENABLE_BITTORRENT
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());

  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(
      (int)100_k, e_->getRequestGroupMan()->getMaxOverallDownloadSpeedLimit());
  CPPUNIT_ASSERT_EQUAL(std::string("102400"),
                       e_->getOption()->get(PREF_MAX_OVERALL_DOWNLOAD_LIMIT));
  CPPUNIT_ASSERT_EQUAL(std::string("1024"),
                       e_->getOption()->get(PREF_MAX_CONNECTION_PER_SERVER));
#ifdef ENABLE_BITTORRENT
  CPPUNIT_ASSERT_EQUAL(
      (int)50_k, e_->getRequestGroupMan()->getMaxOverallUploadSpeedLimit());
  CPPUNIT_ASSERT_EQUAL(std::string("51200"),
                       e_->getOption()->get(PREF_MAX_OVERALL_UPLOAD_LIMIT));
#endif // ENABLE_BITTORRENT

  req = createReq(ChangeGlobalOptionRpcMethod::getMethodName());
  opt = Dict::g();
  opt->put(PREF_MAX_CONNECTION_PER_SERVER->k, "1025");
  req.params->append(std::move(opt));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
  CPPUNIT_ASSERT_EQUAL(std::string("1024"),
                       e_->getOption()->get(PREF_MAX_CONNECTION_PER_SERVER));

#ifdef ENABLE_ASYNC_DNS
  // 验证切换 async-dns 时会清空进程内残留的 DNS 缓存
  e_->cacheIPAddress("dualstack.example.com", "2001:db8::1", 443);
  CPPUNIT_ASSERT_EQUAL(std::string("2001:db8::1"),
                       e_->findCachedIPAddress("dualstack.example.com", 443));
  req = createReq(ChangeGlobalOptionRpcMethod::getMethodName());
  opt = Dict::g();
  opt->put(PREF_ASYNC_DNS->k, A2_V_FALSE);
  req.params->append(std::move(opt));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(std::string("false"),
                       e_->getOption()->get(PREF_ASYNC_DNS));
  CPPUNIT_ASSERT_EQUAL(std::string(""),
                       e_->findCachedIPAddress("dualstack.example.com", 443));
#endif // ENABLE_ASYNC_DNS
}

void RpcMethodTest::testChangeGlobalOption_withBadOption()
{
  ChangeGlobalOptionRpcMethod m;
  auto req = createReq(ChangeGlobalOptionRpcMethod::getMethodName());
  auto opt = Dict::g();
  opt->put(PREF_MAX_OVERALL_DOWNLOAD_LIMIT->k, "badvalue");
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testChangeGlobalOption_withNotAllowedOption()
{
  ChangeGlobalOptionRpcMethod m;
  auto req = createReq(ChangeGlobalOptionRpcMethod::getMethodName());
  auto opt = Dict::g();
  opt->put(PREF_ENABLE_RPC->k, "100K");
  req.params->append(std::move(opt));
  auto res = m.execute(std::move(req), e_.get());
  // The unacceptable options are just ignored.
  CPPUNIT_ASSERT_EQUAL(0, res.code);
}

void RpcMethodTest::testNoSuchMethod()
{
  NoSuchMethodRpcMethod m;
  auto res = m.execute(createReq("make.hamburger"), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
  CPPUNIT_ASSERT_EQUAL(std::string("No such method: make.hamburger"),
                       getString(downcast<Dict>(res.param), "faultString"));
}

void RpcMethodTest::testTellStatus_withoutGid()
{
  TellStatusRpcMethod m;
  auto res =
      m.execute(createReq(TellStatusRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

namespace {
void addUri(const std::string& uri, const std::shared_ptr<DownloadEngine>& e)
{
  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisParam = List::g();
  urisParam->append(uri);
  req.params->append(std::move(urisParam));
  CPPUNIT_ASSERT_EQUAL(0, m.execute(std::move(req), e.get()).code);
}
} // namespace

#ifdef ENABLE_BITTORRENT
namespace {
void addTorrent(const std::string& torrentFile,
                const std::shared_ptr<DownloadEngine>& e)
{
  AddTorrentRpcMethod m;
  auto req = createReq(AddTorrentRpcMethod::getMethodName());
  req.params->append(readFile(torrentFile));
  auto res = m.execute(std::move(req), e.get());
}
} // namespace
#endif // ENABLE_BITTORRENT

void RpcMethodTest::testTellWaiting()
{
  addUri("http://1/", e_);
  addUri("http://2/", e_);
  addUri("http://3/", e_);
#ifdef ENABLE_BITTORRENT
  addTorrent(A2_TEST_DIR "/single.torrent", e_);
#else  // !ENABLE_BITTORRENT
  addUri("http://4/", e_);
#endif // !ENABLE_BITTORRENT
  auto& rgman = e_->getRequestGroupMan();
  TellWaitingRpcMethod m;
  auto req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(1));
  req.params->append(Integer::g(2));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const List* resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)2, resParams->size());
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 1)->getGID()),
      getString(downcast<Dict>(resParams->get(0)), "gid"));
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 2)->getGID()),
      getString(downcast<Dict>(resParams->get(1)), "gid"));
  // waiting.size() == offset+num
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(1));
  req.params->append(Integer::g(3));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)3, resParams->size());
  // waiting.size() < offset+num
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(1));
  req.params->append(Integer::g(4));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)3, resParams->size());

  // offset = INT32_MAX
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(INT32_MAX));
  req.params->append(Integer::g(1));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)0, resParams->size());
  // num = INT32_MAX
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(1));
  req.params->append(Integer::g(INT32_MAX));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)3, resParams->size());
  // offset=INT32_MAX and num = INT32_MAX
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(INT32_MAX));
  req.params->append(Integer::g(INT32_MAX));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)0, resParams->size());
  // offset=INT32_MIN and num = INT32_MAX
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(INT32_MIN));
  req.params->append(Integer::g(INT32_MAX));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)0, resParams->size());

  // negative offset
  req = createReq(TellWaitingRpcMethod::getMethodName());
  req.params->append(Integer::g(-1));
  req.params->append(Integer::g(2));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)2, resParams->size());
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 3)->getGID()),
      getString(downcast<Dict>(resParams->get(0)), "gid"));
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 2)->getGID()),
      getString(downcast<Dict>(resParams->get(1)), "gid"));
  // negative offset and size < num
  req = RpcRequest(TellWaitingRpcMethod::getMethodName(), List::g());
  req.params->append(Integer::g(-1));
  req.params->append(Integer::g(100));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)4, resParams->size());
  // negative offset and normalized offset < 0
  req = RpcRequest(TellWaitingRpcMethod::getMethodName(), List::g());
  req.params->append(Integer::g(-5));
  req.params->append(Integer::g(100));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)0, resParams->size());
  // negative offset and normalized offset == 0
  req = RpcRequest(TellWaitingRpcMethod::getMethodName(), List::g());
  req.params->append(Integer::g(-4));
  req.params->append(Integer::g(100));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)1, resParams->size());
}

void RpcMethodTest::testTellWaiting_fail()
{
  TellWaitingRpcMethod m;
  auto res =
      m.execute(createReq(TellWaitingRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testGetVersion()
{
  GetVersionRpcMethod m;
  auto res =
      m.execute(createReq(GetVersionRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const Dict* resParams = downcast<Dict>(res.param);
  CPPUNIT_ASSERT_EQUAL(std::string(PACKAGE_VERSION),
                       getString(resParams, "version"));
  const List* featureList = downcast<List>(resParams->get("enabledFeatures"));
  std::string features;
  for (auto i = featureList->begin(); i != featureList->end(); ++i) {
    const String* s = downcast<String>(*i);
    features += s->s();
    features += ", ";
  }
  CPPUNIT_ASSERT_EQUAL(featureSummary() + ", HttpRedirectPolicyV1, ", features);
}

void RpcMethodTest::testGatherStoppedDownload()
{
  std::vector<std::shared_ptr<FileEntry>> fileEntries;
  std::vector<a2_gid_t> followedBy;
  followedBy.push_back(3);
  followedBy.push_back(4);
  auto d = std::make_shared<DownloadResult>();
  d->gid = GroupId::create();
  d->fileEntries = fileEntries;
  d->inMemoryDownload = false;
  d->sessionDownloadLength = UINT64_MAX;
  d->sessionTime = 1_s;
  d->result = error_code::FINISHED;
  d->followedBy = followedBy;
  d->following = 1;
  d->belongsTo = 2;
  auto entry = Dict::g();
  std::vector<std::string> keys;
  gatherStoppedDownload(entry.get(), d, keys);

  const List* followedByRes = downcast<List>(entry->get("followedBy"));
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(3),
                       downcast<String>(followedByRes->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(4),
                       downcast<String>(followedByRes->get(1))->s());
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(1),
                       downcast<String>(entry->get("following"))->s());
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(2),
                       downcast<String>(entry->get("belongsTo"))->s());

  keys.push_back("gid");

  entry = Dict::g();
  gatherStoppedDownload(entry.get(), d, keys);
  CPPUNIT_ASSERT_EQUAL((size_t)1, entry->size());
  CPPUNIT_ASSERT(entry->containsKey("gid"));
}

#ifdef ENABLE_BITTORRENT
void RpcMethodTest::testGatherStoppedDownload_bt()
{
  auto d = std::make_shared<DownloadResult>();
  d->gid = GroupId::create();
  d->infoHash = "2089b05ecca3d829cee5497d2703803b52216d19";
  d->attrs = std::vector<std::shared_ptr<ContextAttribute>>(MAX_CTX_ATTR);

  auto torrentAttr = std::make_shared<TorrentAttribute>();
  torrentAttr->creationDate = 1000000007;
  d->attrs[CTX_ATTR_BT] = torrentAttr;

  auto entry = Dict::g();
  gatherStoppedDownload(entry.get(), d, {});

  auto btDict = downcast<Dict>(entry->get("bittorrent"));
  CPPUNIT_ASSERT(btDict);

  CPPUNIT_ASSERT_EQUAL((int64_t)1000000007,
                       downcast<Integer>(btDict->get("creationDate"))->i());
}
#endif // ENABLE_BITTORRENT

void RpcMethodTest::testGatherProgressCommon()
{
  auto dctx = std::make_shared<DownloadContext>(0, 0, "aria2.tar.bz2");
  std::string uris[] = {"http://localhost/aria2.tar.bz2"};
  dctx->getFirstFileEntry()->addUris(std::begin(uris), std::end(uris));
  auto group =
      std::make_shared<RequestGroup>(GroupId::create(), util::copy(option_));
  group->setDownloadContext(dctx);
  std::vector<std::shared_ptr<RequestGroup>> followedBy;
  for (int i = 0; i < 2; ++i) {
    followedBy.push_back(
        std::make_shared<RequestGroup>(GroupId::create(), util::copy(option_)));
  }

  group->followedBy(followedBy.begin(), followedBy.end());
  auto leader = GroupId::create();
  group->following(leader->getNumericId());
  auto parent = GroupId::create();
  group->belongsTo(parent->getNumericId());

  auto entry = Dict::g();
  std::vector<std::string> keys;
  gatherProgressCommon(entry.get(), group, keys);

  const List* followedByRes = downcast<List>(entry->get("followedBy"));
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(followedBy[0]->getGID()),
                       downcast<String>(followedByRes->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(GroupId::toHex(followedBy[1]->getGID()),
                       downcast<String>(followedByRes->get(1))->s());
  CPPUNIT_ASSERT_EQUAL(leader->toHex(),
                       downcast<String>(entry->get("following"))->s());
  CPPUNIT_ASSERT_EQUAL(parent->toHex(),
                       downcast<String>(entry->get("belongsTo"))->s());
  const List* files = downcast<List>(entry->get("files"));
  CPPUNIT_ASSERT_EQUAL((size_t)1, files->size());
  const Dict* file = downcast<Dict>(files->get(0));
  CPPUNIT_ASSERT_EQUAL(std::string("aria2.tar.bz2"),
                       downcast<String>(file->get("path"))->s());
  CPPUNIT_ASSERT_EQUAL(
      uris[0],
      downcast<String>(
          downcast<Dict>(downcast<List>(file->get("uris"))->get(0))->get("uri"))
          ->s());
  CPPUNIT_ASSERT_EQUAL(e_->getOption()->get(PREF_DIR),
                       downcast<String>(entry->get("dir"))->s());

  keys.push_back("gid");
  entry = Dict::g();
  gatherProgressCommon(entry.get(), group, keys);

  CPPUNIT_ASSERT_EQUAL((size_t)1, entry->size());
  CPPUNIT_ASSERT(entry->containsKey("gid"));
}

#ifdef ENABLE_BITTORRENT
void RpcMethodTest::testGatherBitTorrentMetadata()
{
  auto option = std::make_shared<Option>();
  option->put(PREF_DIR, ".");
  auto dctx = std::make_shared<DownloadContext>();
  bittorrent::load(A2_TEST_DIR "/test.torrent", dctx, option);
  auto btDict = Dict::g();
  gatherBitTorrentMetadata(btDict.get(), bittorrent::getTorrentAttrs(dctx));
  CPPUNIT_ASSERT_EQUAL(std::string("REDNOAH.COM RULES"),
                       downcast<String>(btDict->get("comment"))->s());
  CPPUNIT_ASSERT_EQUAL((int64_t)1123456789,
                       downcast<Integer>(btDict->get("creationDate"))->i());
  CPPUNIT_ASSERT_EQUAL(std::string("multi"),
                       downcast<String>(btDict->get("mode"))->s());
  CPPUNIT_ASSERT_EQUAL(
      std::string("aria2-test"),
      downcast<String>(downcast<Dict>(btDict->get("info"))->get("name"))->s());
  const List* announceList = downcast<List>(btDict->get("announceList"));
  CPPUNIT_ASSERT_EQUAL((size_t)3, announceList->size());
  CPPUNIT_ASSERT_EQUAL(
      std::string("http://tracker1"),
      downcast<String>(downcast<List>(announceList->get(0))->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(
      std::string("http://tracker2"),
      downcast<String>(downcast<List>(announceList->get(1))->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(
      std::string("http://tracker3"),
      downcast<String>(downcast<List>(announceList->get(2))->get(0))->s());
  // Remove some keys
  auto modBtAttrs = bittorrent::getTorrentAttrs(dctx);
  modBtAttrs->comment.clear();
  modBtAttrs->creationDate = 0;
  modBtAttrs->mode = BT_FILE_MODE_NONE;
  modBtAttrs->metadata.clear();
  btDict = Dict::g();
  gatherBitTorrentMetadata(btDict.get(), modBtAttrs);
  CPPUNIT_ASSERT(!btDict->containsKey("comment"));
  CPPUNIT_ASSERT(!btDict->containsKey("creationDate"));
  CPPUNIT_ASSERT(!btDict->containsKey("mode"));
  CPPUNIT_ASSERT(!btDict->containsKey("info"));
  CPPUNIT_ASSERT(btDict->containsKey("announceList"));
}
#endif // ENABLE_BITTORRENT

void RpcMethodTest::testChangePosition()
{
  e_->getRequestGroupMan()->addReservedGroup(
      std::make_shared<RequestGroup>(GroupId::create(), util::copy(option_)));
  e_->getRequestGroupMan()->addReservedGroup(
      std::make_shared<RequestGroup>(GroupId::create(), util::copy(option_)));

  a2_gid_t gid = getReservedGroup(e_->getRequestGroupMan().get(), 0)->getGID();
  ChangePositionRpcMethod m;
  auto req = createReq(ChangePositionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(gid));
  req.params->append(Integer::g(1));
  req.params->append("POS_SET");
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL((int64_t)1, downcast<Integer>(res.param)->i());
  CPPUNIT_ASSERT_EQUAL(
      gid, getReservedGroup(e_->getRequestGroupMan().get(), 1)->getGID());
}

void RpcMethodTest::testChangePosition_fail()
{
  ChangePositionRpcMethod m;
  auto res =
      m.execute(createReq(ChangePositionRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  auto req = createReq(ChangePositionRpcMethod::getMethodName());
  req.params->append("1");
  req.params->append(Integer::g(2));
  req.params->append("bad keyword");
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

namespace {
RpcRequest createChangeUriReq(a2_gid_t gid, size_t fileIndex)
{
  auto req = createReq(ChangeUriRpcMethod::getMethodName());

  req.params->append(GroupId::toHex(gid));   // GID
  req.params->append(Integer::g(fileIndex)); // index of FileEntry
  auto removeuris = List::g();
  removeuris->append("http://example.org/mustremove1");
  removeuris->append("http://example.org/mustremove2");
  removeuris->append("http://example.org/notexist");
  req.params->append(std::move(removeuris));
  return req;
}
} // namespace

void RpcMethodTest::testChangeUri()
{
  std::shared_ptr<FileEntry> files[3];
  for (int i = 0; i < 3; ++i) {
    files[i].reset(new FileEntry());
  }
  files[1]->addUri("http://example.org/aria2.tar.bz2");
  files[1]->addUri("http://example.org/mustremove1");
  files[1]->addUri("http://example.org/mustremove2");
  auto dctx = std::make_shared<DownloadContext>();
  dctx->setFileEntries(&files[0], &files[3]);
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  group->setDownloadContext(dctx);
  e_->getRequestGroupMan()->addReservedGroup(group);

  ChangeUriRpcMethod m;
  auto req = createChangeUriReq(group->getGID(), 2);
  auto adduris = List::g();
  adduris->append("http://example.org/added1");
  adduris->append("http://example.org/added2");
  adduris->append("baduri");
  adduris->append("http://example.org/added3");
  req.params->append(std::move(adduris));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)2, downcast<Integer>(downcast<List>(res.param)->get(0))->i());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)3, downcast<Integer>(downcast<List>(res.param)->get(1))->i());
  CPPUNIT_ASSERT_EQUAL((size_t)0, files[0]->getRemainingUris().size());
  CPPUNIT_ASSERT_EQUAL((size_t)0, files[2]->getRemainingUris().size());
  std::deque<std::string> uris = files[1]->getRemainingUris();
  CPPUNIT_ASSERT_EQUAL((size_t)4, uris.size());
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/aria2.tar.bz2"),
                       uris[0]);
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added1"), uris[1]);
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added2"), uris[2]);
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added3"), uris[3]);

  req = createChangeUriReq(group->getGID(), 2);
  // Change adduris
  adduris = List::g();
  adduris->append("http://example.org/added1-1");
  adduris->append("http://example.org/added1-2");
  req.params->append(std::move(adduris));
  // Set position parameter
  req.params->append(Integer::g(2));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)0, downcast<Integer>(downcast<List>(res.param)->get(0))->i());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)2, downcast<Integer>(downcast<List>(res.param)->get(1))->i());
  uris = files[1]->getRemainingUris();
  CPPUNIT_ASSERT_EQUAL((size_t)6, uris.size());
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added1-1"), uris[2]);
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added1-2"), uris[3]);

  // Change index of FileEntry
  req = createChangeUriReq(group->getGID(), 1);
  adduris = List::g();
  adduris->append("http://example.org/added1-1");
  adduris->append("http://example.org/added1-2");
  req.params->append(std::move(adduris));
  // Set position far beyond the size of uris in FileEntry.
  req.params->append(Integer::g(1000));
  res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)0, downcast<Integer>(downcast<List>(res.param)->get(0))->i());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)2, downcast<Integer>(downcast<List>(res.param)->get(1))->i());
  uris = files[0]->getRemainingUris();
  CPPUNIT_ASSERT_EQUAL((size_t)2, uris.size());
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added1-1"), uris[0]);
  CPPUNIT_ASSERT_EQUAL(std::string("http://example.org/added1-2"), uris[1]);
}

namespace {
RpcRequest createChangeUriEmptyReq(a2_gid_t gid, size_t fileIndex)
{
  auto req = createReq(ChangeUriRpcMethod::getMethodName());

  req.params->append(GroupId::toHex(gid));   // GID
  req.params->append(Integer::g(fileIndex)); // index of FileEntry
  req.params->append(List::g());             // remove uris
  req.params->append(List::g());             // append uris
  return req;
}
} // namespace

void RpcMethodTest::testChangeUri_fail()
{
  std::shared_ptr<FileEntry> files[3];
  for (int i = 0; i < 3; ++i) {
    files[i] = std::make_shared<FileEntry>();
  }
  auto dctx = std::make_shared<DownloadContext>();
  dctx->setFileEntries(&files[0], &files[3]);
  auto group = std::make_shared<RequestGroup>(GroupId::create(), option_);
  group->setDownloadContext(dctx);
  e_->getRequestGroupMan()->addReservedGroup(group);

  ChangeUriRpcMethod m;
  auto req = createChangeUriEmptyReq(group->getGID(), 1);
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  req = createChangeUriEmptyReq(group->getGID(), 0);
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because 2nd argument is less than 1.
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  req = createChangeUriEmptyReq(GroupId::create()->getNumericId(), 1);
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because the given GID does not exist.
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  req = createChangeUriEmptyReq(group->getGID(), 4);
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because FileEntry#3 does not exist.
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  req = createChangeUriEmptyReq(group->getGID(), 1);
  req.params->set(1, String::g("0"));
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because index of FileEntry is string.
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  req = createChangeUriEmptyReq(group->getGID(), 1);
  req.params->set(2, String::g("http://url"));
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because 3rd param is not list.
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  req = createChangeUriEmptyReq(group->getGID(), 1);
  req.params->set(2, List::g());
  req.params->set(3, String::g("http://url"));
  res = m.execute(std::move(req), e_.get());
  // RPC request fails because 4th param is not list.
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testGetSessionInfo()
{
  GetSessionInfoRpcMethod m;
  auto res =
      m.execute(createReq(GetSessionInfoRpcMethod::getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT_EQUAL(util::toHex(e_->getSessionId()),
                       getString(downcast<Dict>(res.param), "sessionId"));
}

void RpcMethodTest::testPause()
{
  std::vector<std::string> uris{
      "http://url1",
      "http://url2",
      "http://url3",
  };
  option_->put(PREF_FORCE_SEQUENTIAL, A2_V_TRUE);
  std::vector<std::shared_ptr<RequestGroup>> groups;
  createRequestGroupForUri(groups, option_, uris);
  CPPUNIT_ASSERT_EQUAL((size_t)3, groups.size());
  e_->getRequestGroupMan()->addReservedGroup(groups);
  {
    PauseRpcMethod m;
    auto req = createReq(PauseRpcMethod::getMethodName());
    req.params->append(GroupId::toHex(groups[0]->getGID()));
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  CPPUNIT_ASSERT(groups[0]->isPauseRequested());
  {
    UnpauseRpcMethod m;
    auto req = createReq(UnpauseRpcMethod::getMethodName());
    req.params->append(GroupId::toHex(groups[0]->getGID()));
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  CPPUNIT_ASSERT(!groups[0]->isPauseRequested());
  {
    PauseAllRpcMethod m;
    auto req = createReq(PauseAllRpcMethod::getMethodName());
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  for (size_t i = 0; i < groups.size(); ++i) {
    CPPUNIT_ASSERT(groups[i]->isPauseRequested());
  }
  {
    UnpauseAllRpcMethod m;
    auto req = createReq(UnpauseAllRpcMethod::getMethodName());
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  for (size_t i = 0; i < groups.size(); ++i) {
    CPPUNIT_ASSERT(!groups[i]->isPauseRequested());
  }
  {
    ForcePauseAllRpcMethod m;
    auto req = createReq(ForcePauseAllRpcMethod::getMethodName());
    auto res = m.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, res.code);
  }
  for (size_t i = 0; i < groups.size(); ++i) {
    CPPUNIT_ASSERT(groups[i]->isPauseRequested());
  }
}

void RpcMethodTest::testSystemMulticall()
{
  SystemMulticallRpcMethod m;
  auto req = createReq("system.multicall");
  auto reqparams = List::g();
  for (int i = 0; i < 2; ++i) {
    auto dict = Dict::g();
    dict->put("methodName", AddUriRpcMethod::getMethodName());
    auto params = List::g();
    auto urisParam = List::g();
    urisParam->append("http://localhost/" + util::itos(i));
    params->append(std::move(urisParam));
    dict->put("params", std::move(params));
    reqparams->append(std::move(dict));
  }
  {
    auto dict = Dict::g();
    dict->put("methodName", "not exists");
    dict->put("params", List::g());
    reqparams->append(std::move(dict));
  }
  {
    reqparams->append("not struct");
  }
  {
    auto dict = Dict::g();
    dict->put("methodName", "system.multicall");
    dict->put("params", List::g());
    reqparams->append(std::move(dict));
  }
  {
    // missing params
    auto dict = Dict::g();
    dict->put("methodName", GetVersionRpcMethod::getMethodName());
    reqparams->append(std::move(dict));
  }
  {
    auto dict = Dict::g();
    dict->put("methodName", GetVersionRpcMethod::getMethodName());
    dict->put("params", List::g());
    reqparams->append(std::move(dict));
  }
  req.params->append(std::move(reqparams));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const List* resParams = downcast<List>(res.param);
  CPPUNIT_ASSERT_EQUAL((size_t)7, resParams->size());
  auto& rgman = e_->getRequestGroupMan();
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 0)->getGID()),
      downcast<String>(downcast<List>(resParams->get(0))->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(
      GroupId::toHex(getReservedGroup(rgman.get(), 1)->getGID()),
      downcast<String>(downcast<List>(resParams->get(1))->get(0))->s());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)1,
      downcast<Integer>(downcast<Dict>(resParams->get(2))->get("faultCode"))
          ->i());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)1,
      downcast<Integer>(downcast<Dict>(resParams->get(3))->get("faultCode"))
          ->i());
  CPPUNIT_ASSERT_EQUAL(
      (int64_t)1,
      downcast<Integer>(downcast<Dict>(resParams->get(4))->get("faultCode"))
          ->i());
  CPPUNIT_ASSERT(downcast<List>(resParams->get(5)));
  CPPUNIT_ASSERT(downcast<List>(resParams->get(6)));
}

void RpcMethodTest::testSystemMulticall_fail()
{
  SystemMulticallRpcMethod m;
  auto res = m.execute(createReq("system.multicall"), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);
}

void RpcMethodTest::testSystemListMethods()
{
#ifdef HAVE_SQLITE3
  // Enable SQLite3 persistence so that all 40 methods (including the 4
  // SQLite-only ones) are advertised.
  e_->getOption()->put(PREF_ENABLE_SQLITE3_PERSISTENCE, A2_V_TRUE);
#endif
  SystemListMethodsRpcMethod m;
  auto res = m.execute(createReq("system.listMethods"), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const auto resParams = downcast<List>(res.param);
  auto& allNames = allMethodNames();

  CPPUNIT_ASSERT_EQUAL(allNames.size(), resParams->size());

  for (size_t i = 0; i < allNames.size(); ++i) {
    const auto s = downcast<String>(resParams->get(i));
    CPPUNIT_ASSERT(s);
    CPPUNIT_ASSERT_EQUAL(allNames[i], s->s());
  }
}

namespace {
// Runs aria2.getCheckpointStatus for `path` and returns the result dict.
const Dict* checkpointStatus(RpcResponse& res)
{
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const Dict* d = downcast<Dict>(res.param);
  CPPUNIT_ASSERT(d);
  return d;
}

std::string dictString(const Dict* d, const char* key)
{
  const String* v = downcast<String>(d->get(key));
  CPPUNIT_ASSERT_MESSAGE(key, v);
  return v->s();
}
} // namespace

void RpcMethodTest::testGetCheckpointStatusControlFile()
{
  // Without sqlite3 persistence the checkpoint is the classic control file
  // named after the output path.
  std::string dir = A2_TEST_OUT_DIR "/aria2_RpcMethodTest";
  std::string resumable = dir + "/cp-present.bin.motrix";
  std::string fresh = dir + "/cp-absent.bin.motrix";
  { std::ofstream(resumable + ".aria2") << "ctrl"; }
  std::remove((fresh + ".aria2").c_str());

  GetCheckpointStatusRpcMethod m;
  auto req = createReq(GetCheckpointStatusRpcMethod::getMethodName());
  req.params->append(resumable);
  auto res = m.execute(std::move(req), e_.get());
  const Dict* d = checkpointStatus(res);
  CPPUNIT_ASSERT_EQUAL(std::string("true"), dictString(d, "exists"));
  CPPUNIT_ASSERT_EQUAL(std::string("control-file"), dictString(d, "store"));

  auto req2 = createReq(GetCheckpointStatusRpcMethod::getMethodName());
  req2.params->append(fresh);
  auto res2 = m.execute(std::move(req2), e_.get());
  CPPUNIT_ASSERT_EQUAL(std::string("false"),
                       dictString(checkpointStatus(res2), "exists"));
  std::remove((resumable + ".aria2").c_str());
}

void RpcMethodTest::testGetCheckpointStatusRejectsMissingPath()
{
  GetCheckpointStatusRpcMethod m;
  auto res = m.execute(createReq(GetCheckpointStatusRpcMethod::getMethodName()),
                       e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res.code);

  auto req = createReq(GetCheckpointStatusRpcMethod::getMethodName());
  req.params->append("");
  auto res2 = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(1, res2.code);
}

#ifdef HAVE_SQLITE3
void RpcMethodTest::testGetCheckpointStatusSqlite3()
{
  // With sqlite3 persistence the engine reads task_progress, never the
  // control file. The answer must come from that store (Motrix#2187).
  std::string dbPath = std::string(A2_TEST_OUT_DIR) + "/checkpoint_status.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  auto* storePtr = store.get();
  e_->setSqlite3Store(std::move(store));

  std::string dir = A2_TEST_OUT_DIR "/aria2_RpcMethodTest";
  std::string saved = dir + "/sqlite-saved.bin.motrix";
  std::string stray = dir + "/sqlite-stray.bin.motrix";
  CPPUNIT_ASSERT_EQUAL(
      SQLITE_OK,
      sqlite3_exec(storePtr->raw(),
                   ("INSERT INTO task_progress(gid, out_path, piece_length,"
                    " total_length, bitfield, digest, updated_at) VALUES"
                    " ('00000000000000aa', '" +
                    saved + "', 1024, 2048, X'80', X'', 1)")
                       .c_str(),
                   nullptr, nullptr, nullptr));
  // A leftover control file is not what this engine would read.
  { std::ofstream(stray + ".aria2") << "ctrl"; }

  GetCheckpointStatusRpcMethod m;
  auto req = createReq(GetCheckpointStatusRpcMethod::getMethodName());
  req.params->append(saved);
  auto res = m.execute(std::move(req), e_.get());
  const Dict* d = checkpointStatus(res);
  CPPUNIT_ASSERT_EQUAL(std::string("true"), dictString(d, "exists"));
  CPPUNIT_ASSERT_EQUAL(std::string("sqlite3"), dictString(d, "store"));

  auto req2 = createReq(GetCheckpointStatusRpcMethod::getMethodName());
  req2.params->append(stray);
  auto res2 = m.execute(std::move(req2), e_.get());
  CPPUNIT_ASSERT_EQUAL(std::string("false"),
                       dictString(checkpointStatus(res2), "exists"));
  std::remove((stray + ".aria2").c_str());
}

void RpcMethodTest::testCheckpointLookupWindowsSemantics()
{
  // aria2 joins --dir and --out with "/" whatever the platform, so a Windows
  // front-end asking with "\\" separators — or a different letter case,
  // which NTFS ignores — must still find the row.
  std::string dbPath = std::string(A2_TEST_OUT_DIR) + "/checkpoint_win.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
  Sqlite3PersistenceStore store(dbPath);
  store.open();
  CPPUNIT_ASSERT_EQUAL(
      SQLITE_OK,
      sqlite3_exec(store.raw(),
                   "INSERT INTO task_progress(gid, out_path, piece_length,"
                   " total_length, bitfield, digest, updated_at) VALUES"
                   " ('00000000000000bb', 'C:\\Downloads/Setup.EXE.motrix',"
                   " 1024, 2048, X'80', X'', 1)",
                   nullptr, nullptr, nullptr));
  CPPUNIT_ASSERT(Sqlite3BtProgressInfoFile::existsForPath(
      store, "C:\\Downloads\\setup.exe.motrix", true));
  CPPUNIT_ASSERT(Sqlite3BtProgressInfoFile::existsForPath(
      store, "c:/downloads/SETUP.exe.motrix", true));
  // POSIX semantics stay exact.
  CPPUNIT_ASSERT(!Sqlite3BtProgressInfoFile::existsForPath(
      store, "C:\\Downloads\\setup.exe.motrix", false));
  CPPUNIT_ASSERT(Sqlite3BtProgressInfoFile::existsForPath(
      store, "C:\\Downloads/Setup.EXE.motrix", false));
  store.finalCheckpointAndClose();
}
#endif // HAVE_SQLITE3

void RpcMethodTest::testSystemListNotifications()
{
  SystemListNotificationsRpcMethod m;
  auto res = m.execute(createReq("system.listNotifications"), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const auto resParams = downcast<List>(res.param);
  auto& allNames = allNotificationsNames();

  CPPUNIT_ASSERT_EQUAL(allNames.size(), resParams->size());

  for (size_t i = 0; i < allNames.size(); ++i) {
    const auto s = downcast<String>(resParams->get(i));
    CPPUNIT_ASSERT(s);
    CPPUNIT_ASSERT_EQUAL(allNames[i], s->s());
  }
}

#ifdef HAVE_SQLITE3
void RpcMethodTest::testSystemListMethodsExcludesSqlite3WhenDisabled()
{
  // Default: --enable-sqlite3-persistence=false (option_->put never sets it).
  // Verify the 4 SQLite-only method names are absent.
  e_->getOption()->put(PREF_ENABLE_SQLITE3_PERSISTENCE, A2_V_FALSE);
  SystemListMethodsRpcMethod m;
  auto res = m.execute(createReq(SystemListMethodsRpcMethod::getMethodName()),
                       e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const List* list = downcast<List>(res.param.get());
  CPPUNIT_ASSERT(list != nullptr);

  std::set<std::string> names;
  for (auto& v : *list) {
    if (auto* s = downcast<String>(v)) {
      names.insert(s->s());
    }
  }

  CPPUNIT_ASSERT(names.find("aria2.getDownloadResultCount") == names.end());
  CPPUNIT_ASSERT(names.find("aria2.searchDownloadResult") == names.end());
  CPPUNIT_ASSERT(names.find("aria2.exportSession") == names.end());
  CPPUNIT_ASSERT(names.find("aria2.requeueDownloadResult") == names.end());

  // Now flip the flag and verify the 4 method names appear.
  e_->getOption()->put(PREF_ENABLE_SQLITE3_PERSISTENCE, A2_V_TRUE);
  res = m.execute(createReq(SystemListMethodsRpcMethod::getMethodName()),
                  e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  list = downcast<List>(res.param.get());
  CPPUNIT_ASSERT(list != nullptr);
  names.clear();
  for (auto& v : *list) {
    if (auto* s = downcast<String>(v)) {
      names.insert(s->s());
    }
  }
  CPPUNIT_ASSERT(names.find("aria2.getDownloadResultCount") != names.end());
  CPPUNIT_ASSERT(names.find("aria2.searchDownloadResult") != names.end());
  CPPUNIT_ASSERT(names.find("aria2.exportSession") != names.end());
  CPPUNIT_ASSERT(names.find("aria2.requeueDownloadResult") != names.end());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testSaveSessionRpcWritesBothBackends()
{
  std::string textPath =
      std::string(A2_TEST_OUT_DIR) + "/save_session_dual.txt";
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/save_session_dual.db";
  std::remove(textPath.c_str());
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  e_->getOption()->put(PREF_SAVE_SESSION, textPath);

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  auto* storePtr = store.get();
  e_->setSqlite3Store(std::move(store));

  // Add one reserved RG so the task table has something to write.
  auto dctx = std::make_shared<DownloadContext>(0, 0, "");
  dctx->getFirstFileEntry()->addUri("http://example.com/x");
  auto rg = std::make_shared<RequestGroup>(GroupId::create(), option_);
  rg->setDownloadContext(dctx);
  e_->getRequestGroupMan()->addReservedGroup(rg);

  SaveSessionRpcMethod m;
  auto res = m.execute(createReq(SaveSessionRpcMethod::getMethodName()),
                       e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  // Assert text file was written.
  CPPUNIT_ASSERT(File(textPath).exists());

  // Assert DB has 1 row in task table.
  sqlite3_stmt* stmt = nullptr;
  CPPUNIT_ASSERT_EQUAL(SQLITE_OK,
                       sqlite3_prepare_v2(storePtr->raw(),
                                          "SELECT COUNT(*) FROM task", -1,
                                          &stmt, nullptr));
  CPPUNIT_ASSERT_EQUAL(SQLITE_ROW, sqlite3_step(stmt));
  CPPUNIT_ASSERT_EQUAL(1, sqlite3_column_int(stmt, 0));
  sqlite3_finalize(stmt);

  // Cleanup.
  std::remove(textPath.c_str());
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3


#ifdef HAVE_SQLITE3
void RpcMethodTest::testChangePositionPersistsOrder()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/change_position_persists.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  auto* storePtr = store.get();
  e_->setSqlite3Store(std::move(store));

  // Add 5 reserved RGs in order; record their gids.
  std::vector<a2_gid_t> gids;
  for (int i = 0; i < 5; ++i) {
    auto dctx = std::make_shared<DownloadContext>(0, 0, "");
    dctx->getFirstFileEntry()->addUri(
        std::string("http://example.com/file") + util::itos(i));
    auto rg = std::make_shared<RequestGroup>(GroupId::create(), option_);
    rg->setDownloadContext(dctx);
    e_->getRequestGroupMan()->addReservedGroup(rg);
    gids.push_back(rg->getGID());
  }

  // Pre-seed the task table so every gid has a row at queue_position 0..4.
  if (auto* ss = e_->getSqlite3SessionStore()) {
    ss->saveAllTasks(e_->getRequestGroupMan().get());
  }

  // Invoke changePosition: move task at index 2 (gids[2]) to position 0 (POS_SET).
  ChangePositionRpcMethod m;
  auto req = createReq(ChangePositionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(gids[2]));
  req.params->append(Integer::g(0));
  req.params->append(String::g("POS_SET"));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  // Expected order after move: gids[2], gids[0], gids[1], gids[3], gids[4]
  std::vector<std::string> expected = {
      GroupId::toHex(gids[2]), GroupId::toHex(gids[0]),
      GroupId::toHex(gids[1]), GroupId::toHex(gids[3]),
      GroupId::toHex(gids[4])};

  sqlite3_stmt* stmt = nullptr;
  CPPUNIT_ASSERT_EQUAL(
      SQLITE_OK,
      sqlite3_prepare_v2(storePtr->raw(),
                         "SELECT gid FROM task ORDER BY queue_position ASC", -1,
                         &stmt, nullptr));
  std::vector<std::string> dbOrder;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    std::string gidHex(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)),
                       static_cast<size_t>(sqlite3_column_bytes(stmt, 0)));
    dbOrder.push_back(gidHex);
  }
  sqlite3_finalize(stmt);

  CPPUNIT_ASSERT_EQUAL(expected.size(), dbOrder.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    CPPUNIT_ASSERT_EQUAL(expected[i], dbOrder[i]);
  }

  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testChangeOptionPersistsToDb()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/change_option_persists.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  auto* storePtr = store.get();
  e_->setSqlite3Store(std::move(store));

  // Add a reserved RG
  auto dctx = std::make_shared<DownloadContext>(0, 0, "");
  dctx->getFirstFileEntry()->addUri("http://example.com/x");
  auto rg = std::make_shared<RequestGroup>(GroupId::create(), option_);
  rg->setDownloadContext(dctx);
  e_->getRequestGroupMan()->addReservedGroup(rg);

  // Invoke ChangeOption with max-connection-per-server=5
  ChangeOptionRpcMethod m;
  auto req = createReq(ChangeOptionRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(rg->getGID()));
  auto opts = Dict::g();
  opts->put("max-connection-per-server", "5");
  req.params->append(std::move(opts));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  // SELECT serialized FROM task WHERE gid = ?
  sqlite3_stmt* stmt = nullptr;
  CPPUNIT_ASSERT_EQUAL(
      SQLITE_OK,
      sqlite3_prepare_v2(storePtr->raw(),
                         "SELECT serialized FROM task WHERE gid = ?", -1,
                         &stmt, nullptr));
  std::string gidHex = GroupId::toHex(rg->getGID());
  sqlite3_bind_text(stmt, 1, gidHex.data(), gidHex.size(), SQLITE_STATIC);
  CPPUNIT_ASSERT_EQUAL(SQLITE_ROW, sqlite3_step(stmt));
  std::string serialized(
      reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)));
  sqlite3_finalize(stmt);

  CPPUNIT_ASSERT(serialized.find("max-connection-per-server=5") !=
                 std::string::npos);

  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testAddUriPersistsTaskRow()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/add_uri_persists.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  auto* storePtr = store.get();
  e_->setSqlite3Store(std::move(store));

  AddUriRpcMethod m;
  auto req = createReq(AddUriRpcMethod::getMethodName());
  auto urisList = List::g();
  urisList->append("http://example.com/y");
  req.params->append(std::move(urisList));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  sqlite3_stmt* stmt = nullptr;
  CPPUNIT_ASSERT_EQUAL(SQLITE_OK,
      sqlite3_prepare_v2(storePtr->raw(),
                         "SELECT COUNT(*) FROM task", -1, &stmt, nullptr));
  CPPUNIT_ASSERT_EQUAL(SQLITE_ROW, sqlite3_step(stmt));
  CPPUNIT_ASSERT_EQUAL(1, sqlite3_column_int(stmt, 0));
  sqlite3_finalize(stmt);

  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testTellStoppedUniqueHistory()
{
  const std::string path = A2_TEST_OUT_DIR "/tell_stopped_unique.db";
  std::remove(path.c_str());
  auto store = make_unique<Sqlite3PersistenceStore>(path);
  store->open();
  e_->setSqlite3Store(std::move(store));
  Sqlite3DownloadResultRepository repo(e_->getSqlite3Store());
  auto& manager = e_->getRequestGroupMan();
  manager->setRepository(&repo);
  manager->setMaxDownloadResult(2);
  option_->put(PREF_SQLITE3_HISTORY_LIMIT, "-1");

  auto stopped = [&](int offset, int num) {
    TellStoppedRpcMethod method;
    auto req = createReq(method.getMethodName());
    req.params->append(Integer::g(offset));
    req.params->append(Integer::g(num));
    auto keys = List::g();
    keys->append("gid");
    req.params->append(std::move(keys));
    auto result = method.execute(std::move(req), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, result.code);
    const auto* list = downcast<List>(result.param);
    CPPUNIT_ASSERT(list);
    std::vector<std::string> ids;
    for (auto& item : *list) {
      ids.push_back(dictString(downcast<Dict>(item), "gid"));
    }
    return ids;
  };
  auto checkCounts = [&](int64_t expected) {
    GetGlobalStatRpcMethod method;
    auto result = method.execute(createReq(method.getMethodName()), e_.get());
    CPPUNIT_ASSERT_EQUAL(0, result.code);
    const auto* stats = downcast<Dict>(result.param);
    CPPUNIT_ASSERT(stats);
    CPPUNIT_ASSERT_EQUAL(util::itos(expected), dictString(stats, "numStopped"));
    CPPUNIT_ASSERT_EQUAL(util::itos(expected),
                         dictString(stats, "numStoppedTotal"));
    CPPUNIT_ASSERT_EQUAL(expected, manager->getDownloadResultsCount());
  };

  // A database restored after restart may hold several attempts per GID.
  auto a = createDownloadResult(error_code::TIME_OUT, "http://host/a");
  auto b = createDownloadResult(error_code::FINISHED, "http://host/b");
  repo.insert(a);
  repo.insert(b);
  a->result = error_code::FINISHED;
  repo.insert(a);
  CPPUNIT_ASSERT_EQUAL(
      SQLITE_OK, sqlite3_exec(e_->getSqlite3Store()->raw(),
                              "UPDATE download_history SET finished_at=1",
                              nullptr, nullptr, nullptr));
  const auto ga = a->gid->toHex();
  const auto gb = b->gid->toHex();
  using Ids = std::vector<std::string>;
  CPPUNIT_ASSERT(stopped(0, 10) == Ids({gb, ga}));
  CPPUNIT_ASSERT(stopped(-1, 10) == Ids({ga, gb}));
  checkCounts(2);
  const auto latest = repo.fetchByGid(a->gid->getNumericId());
  CPPUNIT_ASSERT(latest);
  CPPUNIT_ASSERT_EQUAL(error_code::FINISHED, latest->result);
  CPPUNIT_ASSERT_EQUAL(error_code::FINISHED,
                       manager->getDownloadResultsRange(-1, 1, true)[0]->result);

  // An older history entry must not compete with a restored live owner.
  auto waiting = std::make_shared<RequestGroup>(b->gid, option_);
  manager->addReservedGroup(waiting);
  CPPUNIT_ASSERT(stopped(0, 10) == Ids({ga}));
  checkCounts(1);
  manager->removeReservedGroup(waiting->getGID());

  // The memory window shadows DB copies, including an older attempt of A.
  auto c = createDownloadResult(error_code::FINISHED, "http://host/c");
  const auto gc = c->gid->toHex();
  manager->addDownloadResult(a);
  manager->addDownloadResult(c);
  checkCounts(3);
  CPPUNIT_ASSERT(stopped(0, 2) == Ids({gb, ga}));
  CPPUNIT_ASSERT(stopped(2, 2) == Ids({gc}));
  CPPUNIT_ASSERT(stopped(-1, 2) == Ids({gc, ga}));
  CPPUNIT_ASSERT(stopped(-2, 2) == Ids({ga, gb}));
  CPPUNIT_ASSERT(stopped(-3, 2) == Ids({gb}));
  CPPUNIT_ASSERT(stopped(INT_MIN, 1).empty());
  CPPUNIT_ASSERT(stopped(INT_MAX, INT_MAX).empty());
  CPPUNIT_ASSERT(stopped(1, INT_MAX) == Ids({ga, gc}));
  CPPUNIT_ASSERT(stopped(0, 0).empty());
  CPPUNIT_ASSERT_EQUAL(int64_t(5), repo.countAll());

  // A cold history row deleted outside this connection also invalidates
  // the cache, even though no memory owner changed.
  sqlite3* writer = nullptr;
  CPPUNIT_ASSERT_EQUAL(SQLITE_OK, sqlite3_open(path.c_str(), &writer));
  const auto sql = "DELETE FROM download_history WHERE gid='" + gb + "'";
  const auto rc = sqlite3_exec(writer, sql.c_str(), nullptr, nullptr, nullptr);
  sqlite3_close(writer);
  CPPUNIT_ASSERT_EQUAL(SQLITE_OK, rc);
  checkCounts(2);
  CPPUNIT_ASSERT(stopped(0, 10) == Ids({ga, gc}));
  repo.insert(b);
  checkCounts(3);

  // Trimming the DB leaves memory-only results visible.
  repo.trimToCap(0, false);
  checkCounts(2);
  CPPUNIT_ASSERT(stopped(0, 10) == Ids({ga, gc}));
  manager->removeDownloadResult(a->gid->getNumericId());
  checkCounts(1);
  manager->purgeDownloadResult();
  checkCounts(0);
  manager->setRepository(nullptr);
  // Without persistence the session total still includes evicted results.
  manager->setMaxDownloadResult(1);
  manager->addDownloadResult(a);
  manager->addDownloadResult(c);
  CPPUNIT_ASSERT(stopped(-1, 10) == Ids({gc}));
  GetGlobalStatRpcMethod stats;
  auto res = stats.execute(createReq(stats.getMethodName()), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  const auto* dict = downcast<Dict>(res.param);
  CPPUNIT_ASSERT(dict);
  CPPUNIT_ASSERT_EQUAL(std::string("1"), dictString(dict, "numStopped"));
  CPPUNIT_ASSERT_EQUAL(std::string("4"), dictString(dict, "numStoppedTotal"));
  e_->getSqlite3Store()->finalCheckpointAndClose();
  std::remove(path.c_str());
}

void RpcMethodTest::testTellStoppedReadsBeyondMemoryCache()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/tell_stopped_db.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));

  // Construct a repo and wire it into the RGM.
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  Sqlite3DownloadResultRepository* repoPtr = repo.get();
  e_->getRequestGroupMan()->setRepository(repoPtr);

  // Set max-download-result=2 so memory FIFO is small. Documents the spec
  // scenario where DB holds more history than fits in memory.
  e_->getOption()->put(PREF_MAX_DOWNLOAD_RESULT, "2");

  // Insert 5 rows directly into DB via repo->insert.
  for (int i = 0; i < 5; ++i) {
    auto dr = std::make_shared<DownloadResult>();
    dr->gid = GroupId::create();
    dr->result = error_code::FINISHED;
    dr->option = option_;
    dr->fileEntries.push_back(std::make_shared<FileEntry>(
        std::string("/tmp/file") + util::itos(i), 1024, 0));
    dr->totalLength = 1024;
    dr->completedLength = 1024;
    // pieceLength must be > 0 so BitfieldMan(pieceLength, totalLength) is valid
    // when gatherStoppedDownload builds the files entry.
    dr->numPieces = static_cast<size_t>(1);
    dr->pieceLength = 1024;
    dr->belongsTo = 0;
    dr->inMemoryDownload = false;
    repoPtr->insert(dr);
  }

  // Verify DB has 5.
  CPPUNIT_ASSERT_EQUAL(int64_t(5), repoPtr->countAll());

  // Call tellStopped(0, 5) — should return all 5 from DB.
  TellStoppedRpcMethod m;
  auto req = createReq(TellStoppedRpcMethod::getMethodName());
  req.params->append(Integer::g(0));
  req.params->append(Integer::g(5));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const List* list = downcast<List>(res.param.get());
  CPPUNIT_ASSERT(list != nullptr);
  CPPUNIT_ASSERT_EQUAL(static_cast<size_t>(5), list->size());

  // Cleanup.
  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testTellStoppedAfterCascadedAddDownloadResult()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/tell_stopped_cascade.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  option_->put(PREF_SQLITE3_HISTORY_LIMIT, "-1");
  // Build a real DownloadResult and call addDownloadResult to trigger the
  // Phase C cascade (push to mem AND insert to DB). This replicates the
  // live scenario where mem holds the GroupId slot while the DB has the
  // matching row.
  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  dr->fileEntries.push_back(std::make_shared<FileEntry>(
      "/tmp/tellstopped_cascade.bin", 1024, 0));
  dr->totalLength = 1024;
  dr->completedLength = 1024;
  dr->numPieces = 1;
  dr->pieceLength = 1024;
  e_->getRequestGroupMan()->addDownloadResult(dr);
  CPPUNIT_ASSERT_EQUAL(int64_t(1), repo->countAll());

  TellStoppedRpcMethod m;
  auto req = createReq(TellStoppedRpcMethod::getMethodName());
  req.params->append(Integer::g(0));
  req.params->append(Integer::g(10));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const List* list = downcast<List>(res.param.get());
  CPPUNIT_ASSERT(list != nullptr);
  CPPUNIT_ASSERT_EQUAL(size_t(1), list->size());
  const auto* entry = downcast<Dict>(list->get(0));
  CPPUNIT_ASSERT(entry);
  CPPUNIT_ASSERT_EQUAL(dr->gid->toHex(), dictString(entry, "gid"));

  e_->getRequestGroupMan()->setRepository(nullptr);
  e_->getSqlite3Store()->finalCheckpointAndClose();
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testGetDownloadResultCount()
{
  std::string dbPath = std::string(A2_TEST_OUT_DIR) + "/get_drc.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));

  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // Insert 3 history rows directly via repo->insert.
  for (int i = 0; i < 3; ++i) {
    auto dr = std::make_shared<DownloadResult>();
    dr->gid = GroupId::create();
    dr->result = error_code::FINISHED;
    dr->option = option_;
    dr->fileEntries.push_back(std::make_shared<FileEntry>(
        std::string("/tmp/grc") + util::itos(i), 1024, 0));
    dr->totalLength = 1024;
    dr->completedLength = 1024;
    dr->numPieces = static_cast<size_t>(1);
    dr->pieceLength = 1024;
    repo->insert(dr);
  }

  GetDownloadResultCountRpcMethod m;
  auto req = createReq(GetDownloadResultCountRpcMethod::getMethodName());
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const Dict* resDict = downcast<Dict>(res.param.get());
  CPPUNIT_ASSERT(resDict != nullptr);
  CPPUNIT_ASSERT_EQUAL(std::string("3"), getString(resDict, "count"));

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testSearchByPathLikeAndStatus()
{
  std::string dbPath = std::string(A2_TEST_OUT_DIR) + "/search_dr.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  auto makeDr = [&](error_code::Value status, const std::string& filePath) {
    auto dr = std::make_shared<DownloadResult>();
    dr->gid = GroupId::create();
    dr->result = status;
    dr->option = option_;
    dr->fileEntries.push_back(std::make_shared<FileEntry>(filePath, 1024, 0));
    dr->totalLength = 1024;
    dr->completedLength = 1024;
    dr->numPieces = static_cast<size_t>(1);
    dr->pieceLength = 1024;
    return dr;
  };

  // 3 entries: 2 with /foo/bar.iso, 1 with /foo/baz.iso.
  // Status: complete, complete, error.
  repo->insert(makeDr(error_code::FINISHED, "/foo/bar.iso"));      // complete
  repo->insert(makeDr(error_code::FINISHED, "/foo/baz.iso"));      // complete
  repo->insert(makeDr(error_code::UNKNOWN_ERROR, "/foo/bar.iso")); // error

  SearchDownloadResultRpcMethod m;
  auto req = createReq(SearchDownloadResultRpcMethod::getMethodName());
  auto query = Dict::g();
  query->put("status", "complete");
  query->put("pathLike", "%bar%");
  req.params->append(std::move(query));
  req.params->append(Integer::g(0));
  req.params->append(Integer::g(10));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const List* list = downcast<List>(res.param.get());
  CPPUNIT_ASSERT(list != nullptr);
  CPPUNIT_ASSERT_EQUAL(static_cast<size_t>(1), list->size());

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testExportSessionWritesSerializerOutput()
{
  std::string outPath =
      std::string(A2_TEST_OUT_DIR) + "/export_session_test.txt";
  std::remove(outPath.c_str());

  // Add 1 reserved RG so there's something to export.
  auto dctx = std::make_shared<DownloadContext>(0, 0, "");
  dctx->getFirstFileEntry()->addUri("http://example.com/exported");
  auto rg = std::make_shared<RequestGroup>(GroupId::create(), option_);
  rg->setDownloadContext(dctx);
  e_->getRequestGroupMan()->addReservedGroup(rg);

  ExportSessionRpcMethod m;
  auto req = createReq(ExportSessionRpcMethod::getMethodName());
  req.params->append(outPath);
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  CPPUNIT_ASSERT(File(outPath).exists());

  std::remove(outPath.c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testRequeueViaSerializedText()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/requeue_serialized.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // Construct a DR with a file entry that has a URI so that
  // SessionSerializer::renderResult produces non-empty serialized text.
  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  auto fe = std::make_shared<FileEntry>("/tmp/requeue.bin", 1024, 0);
  fe->addUri("http://example.com/requeue.bin");
  dr->fileEntries.push_back(std::move(fe));
  dr->totalLength = 1024;
  dr->completedLength = 1024;
  dr->numPieces = static_cast<size_t>(1);
  dr->pieceLength = 1024;

  repo->insert(dr);
  a2_gid_t historicalGid = dr->gid->getNumericId();
  // Free the GroupId slot so that requeue can use create() safely.
  dr.reset();

  RequeueDownloadResultRpcMethod m;
  auto req = createReq(RequeueDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(historicalGid));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const Dict* respDict = downcast<Dict>(res.param.get());
  CPPUNIT_ASSERT(respDict != nullptr);
  CPPUNIT_ASSERT_EQUAL(std::string("serialized-text"),
                       getString(respDict, "strategy"));
  // The new GID should differ from the historical GID.
  CPPUNIT_ASSERT(getString(respDict, "gid") !=
                 GroupId::toHex(historicalGid));

  // Verify a new RG was added to reservedGroups.
  CPPUNIT_ASSERT_EQUAL(
      static_cast<size_t>(1),
      e_->getRequestGroupMan()->getReservedGroups().size());

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testRequeueFailsWhenNothingAvailable()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/requeue_fail.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // DR with NO recoverable source: no URI (so serialized=''), no info_hash,
  // no metadata_uri, no bt_local_path.
  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  // FileEntry with no URI: renderResult returns empty string.
  dr->fileEntries.push_back(
      std::make_shared<FileEntry>("/tmp/requeue_empty.bin", 0, 0));
  dr->totalLength = 0;
  dr->completedLength = 0;
  dr->numPieces = static_cast<size_t>(1);
  dr->pieceLength = 1024;

  repo->insert(dr);
  a2_gid_t historicalGid = dr->gid->getNumericId();
  dr.reset();

  RequeueDownloadResultRpcMethod m;
  auto req = createReq(RequeueDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(historicalGid));
  auto res = m.execute(std::move(req), e_.get());
  // All priorities exhausted: should fail with code != 0.
  CPPUNIT_ASSERT(res.code != 0);

  // No RG should have been added.
  CPPUNIT_ASSERT_EQUAL(
      static_cast<size_t>(0),
      e_->getRequestGroupMan()->getReservedGroups().size());

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testRequeueViaSourceUri()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/requeue_sourceuri.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // DR with no file URIs (serialized='') and no info_hash, so priorities
  // 1, 4, 5 are skipped. metadata_uri will be set to a remote metalink
  // (.meta4) URL via a direct SQL UPDATE after insert to exercise priority 3.
  // A metalink URL (rather than a magnet) keeps this test independent of
  // BitTorrent: priority 3 also matches ^https?://.*\.(torrent|metalink|meta4)$,
  // whereas magnet: is only recognized when ENABLE_BITTORRENT is compiled in
  // (so the magnet form failed the --disable-bittorrent CI build).
  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  dr->fileEntries.push_back(
      std::make_shared<FileEntry>("/tmp/requeue_src.bin", 0, 0));
  dr->totalLength = 0;
  dr->completedLength = 0;
  dr->numPieces = static_cast<size_t>(1);
  dr->pieceLength = 1024;

  repo->insert(dr);
  a2_gid_t historicalGid = dr->gid->getNumericId();
  dr.reset();

  // Patch metadata_uri to a remote metalink URL directly in the DB.
  {
    sqlite3* db = e_->getSqlite3Store()->raw();
    std::string gidHex = GroupId::toHex(historicalGid);
    sqlite3_stmt* updStmt = nullptr;
    const char* updSql =
        "UPDATE download_history SET metadata_uri = ? WHERE gid = ?";
    CPPUNIT_ASSERT_EQUAL(
        SQLITE_OK,
        sqlite3_prepare_v2(db, updSql, -1, &updStmt, nullptr));
    std::string metadataUri = "https://example.org/foo.meta4";
    sqlite3_bind_text(updStmt, 1, metadataUri.data(),
                      static_cast<int>(metadataUri.size()), SQLITE_STATIC);
    sqlite3_bind_text(updStmt, 2, gidHex.data(),
                      static_cast<int>(gidHex.size()), SQLITE_STATIC);
    CPPUNIT_ASSERT_EQUAL(SQLITE_DONE, sqlite3_step(updStmt));
    sqlite3_finalize(updStmt);
  }

  RequeueDownloadResultRpcMethod m;
  auto req = createReq(RequeueDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(historicalGid));
  auto res = m.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, res.code);

  const Dict* respDict = downcast<Dict>(res.param.get());
  CPPUNIT_ASSERT(respDict != nullptr);
  CPPUNIT_ASSERT_EQUAL(std::string("source-uri"),
                       getString(respDict, "strategy"));
  CPPUNIT_ASSERT(getString(respDict, "gid") !=
                 GroupId::toHex(historicalGid));

  CPPUNIT_ASSERT_EQUAL(
      static_cast<size_t>(1),
      e_->getRequestGroupMan()->getReservedGroups().size());

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testRemoveDownloadResultPurgesHistoricalGid()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/remove_result_historical.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // A DR whose GroupId slot has been released models history evicted from
  // the in-memory window (--max-download-result FIFO): the row lives only
  // in the sqlite3 repository, not in the live GID registry.
  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  auto fe = std::make_shared<FileEntry>("/tmp/remove_hist.bin", 1024, 0);
  fe->addUri("http://example.com/remove_hist.bin");
  dr->fileEntries.push_back(std::move(fe));
  dr->totalLength = 1024;
  dr->completedLength = 1024;
  dr->numPieces = static_cast<size_t>(1);
  dr->pieceLength = 1024;

  repo->insert(dr);
  a2_gid_t historicalGid = dr->gid->getNumericId();
  dr.reset();

  RemoveDownloadResultRpcMethod m;
  auto req = createReq(RemoveDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(historicalGid));
  auto res = m.execute(std::move(req), e_.get());

  // A client that receives OK erases its own record; the durable row must
  // actually be gone or aria2 reloads it as an orphan on the next restart.
  CPPUNIT_ASSERT_EQUAL(0, res.code);
  CPPUNIT_ASSERT(!repo->fetchByGid(historicalGid));

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
void RpcMethodTest::testRemoveDownloadResultAbsentGidReportsNotFound()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/remove_result_absent.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<Sqlite3DownloadResultRepository>(
      e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  // A gid absent from BOTH the live registry and the repository must keep
  // reporting "is not found": clients treat that exact wording as the
  // idempotent already-absent outcome (motrix-turbo isNotFoundError).
  a2_gid_t absentGid;
  {
    auto slot = GroupId::create();
    absentGid = slot->getNumericId();
  }

  RemoveDownloadResultRpcMethod m;
  auto req = createReq(RemoveDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(absentGid));
  auto res = m.execute(std::move(req), e_.get());

  CPPUNIT_ASSERT_EQUAL(1, res.code);
  const std::string fault =
      getString(downcast<Dict>(res.param), "faultString");
  CPPUNIT_ASSERT(fault.find("is not found") != std::string::npos);

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

#ifdef HAVE_SQLITE3
namespace {
// Fault-injection double: deleteByGid raising models SQLITE_BUSY, an I/O
// error, or a full disk while the history row still exists durably.
class ThrowingDeleteRepository : public Sqlite3DownloadResultRepository {
public:
  using Sqlite3DownloadResultRepository::Sqlite3DownloadResultRepository;
  bool deleteByGid(a2_gid_t) override
  {
    throw DL_ABORT_EX("sqlite3-persistence: simulated SQLITE_BUSY");
  }
};
} // namespace

void RpcMethodTest::testRemoveDownloadResultStoreFailureIsNotNotFound()
{
  std::string dbPath =
      std::string(A2_TEST_OUT_DIR) + "/remove_result_store_failure.db";
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());

  auto store = make_unique<Sqlite3PersistenceStore>(dbPath);
  store->open();
  e_->setSqlite3Store(std::move(store));
  auto repo = make_unique<ThrowingDeleteRepository>(e_->getSqlite3Store());
  e_->getRequestGroupMan()->setRepository(repo.get());

  auto dr = std::make_shared<DownloadResult>();
  dr->gid = GroupId::create();
  dr->result = error_code::FINISHED;
  dr->option = option_;
  auto fe = std::make_shared<FileEntry>("/tmp/store_failure.bin", 1024, 0);
  fe->addUri("http://example.com/store_failure.bin");
  dr->fileEntries.push_back(std::move(fe));
  dr->totalLength = 1024;
  dr->completedLength = 1024;
  dr->numPieces = static_cast<size_t>(1);
  dr->pieceLength = 1024;

  repo->insert(dr);
  a2_gid_t historicalGid = dr->gid->getNumericId();
  dr.reset();

  RemoveDownloadResultRpcMethod m;
  auto req = createReq(RemoveDownloadResultRpcMethod::getMethodName());
  req.params->append(GroupId::toHex(historicalGid));
  auto res = m.execute(std::move(req), e_.get());

  // A failed persistent delete must surface as an error that clients do
  // NOT read as "already absent": the row still exists, and an "is not
  // found" here makes them erase their own record while the engine row
  // survives and resurrects as an orphan on the next restart.
  CPPUNIT_ASSERT_EQUAL(1, res.code);
  const std::string fault =
      getString(downcast<Dict>(res.param), "faultString");
  CPPUNIT_ASSERT(fault.find("is not found") == std::string::npos);
  CPPUNIT_ASSERT(!!Sqlite3DownloadResultRepository(e_->getSqlite3Store())
                       .fetchByGid(historicalGid));

  e_->getRequestGroupMan()->setRepository(nullptr);
  std::remove(dbPath.c_str());
  std::remove((dbPath + "-wal").c_str());
  std::remove((dbPath + "-shm").c_str());
}
#endif // HAVE_SQLITE3

} // namespace rpc

} // namespace aria2

namespace aria2 { namespace rpc {
void RpcMethodTest::testTaskCookies()
{
  auto record = []() {
    auto c = Dict::g();
    c->put("name", "session");
    c->put("value", "synthetic");
    c->put("domain", ".example.org");
    c->put("path", "/files");
    c->put("secure", Bool::gTrue());
    c->put("expiresAt", Integer::g(2102444800000LL));
    return c;
  };
  auto cookies = List::g();
  cookies->append(record());
  auto store = parseRpcCookies(*cookies);
  CPPUNIT_ASSERT_EQUAL(
      size_t(1), store->criteriaFind("sub.example.org", "/files/a",
                                   1700000000, true).size());
  CPPUNIT_ASSERT(store->criteriaFind("other.org", "/files/a",
                                     1700000000, true).empty());
  CPPUNIT_ASSERT(store->criteriaFind("example.org", "/other",
                                     1700000000, true).empty());
  CPPUNIT_ASSERT(store->criteriaFind("example.org", "/files/a",
                                     1700000000, false).empty());
  CPPUNIT_ASSERT(store->criteriaFind("example.org", "/files/a",
                                     2102444801LL, true).empty());

  auto exact = record();
  exact->put("hostOnly", Bool::gTrue());
  auto exactList = List::g();
  exactList->append(std::move(exact));
  auto exactStore = parseRpcCookies(*exactList);
  CPPUNIT_ASSERT_EQUAL(
      size_t(1), exactStore->criteriaFind("example.org", "/files/a",
                                        1700000000, true).size());
  CPPUNIT_ASSERT(exactStore->criteriaFind("sub.example.org", "/files/a",
                                          1700000000, true).empty());

  for (const auto& field : {"name", "value", "domain", "path"}) {
    auto bad = record();
    bad->put(field, "bad\r\nInjected: true");
    auto list = List::g();
    list->append(std::move(bad));
    CPPUNIT_ASSERT_THROW(parseRpcCookies(*list), DlAbortEx);
  }
  auto bad = record();
  bad->put("secure", "true");
  auto badList = List::g();
  badList->append(std::move(bad));
  CPPUNIT_ASSERT_THROW(parseRpcCookies(*badList), DlAbortEx);

  AddUriWithCookiesRpcMethod method;
  auto req = createReq(AddUriWithCookiesRpcMethod::getMethodName());
  auto uris = List::g();
  uris->append("https://example.org/files/a");
  req.params->append(std::move(uris));
  req.params->append(std::move(cookies));
  auto result = method.execute(std::move(req), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, result.code);
  const auto& group = *e_->getRequestGroupMan()->getReservedGroups().begin();
  CPPUNIT_ASSERT(group->getTaskCookieStorage());
  CPPUNIT_ASSERT(group->getOption()->getAsBool(PREF_REQUIRE_TASK_COOKIES));
  CPPUNIT_ASSERT_EQUAL(size_t(0), e_->getCookieStorage()->size());

  SetTaskCookiesRpcMethod replace;
  auto replaceReq = createReq(SetTaskCookiesRpcMethod::getMethodName());
  replaceReq.params->append(GroupId::toHex(group->getGID()));
  replaceReq.params->append(List::g());
  auto replaced = replace.execute(std::move(replaceReq), e_.get());
  CPPUNIT_ASSERT_EQUAL(0, replaced.code);
  CPPUNIT_ASSERT_EQUAL(size_t(0), group->getTaskCookieStorage()->size());
}
} // namespace rpc
} // namespace aria2
