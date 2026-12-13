/* <!-- copyright */
/*
 * aria2 - The high speed download utility
 *
 * Copyright (C) 2026 Tatsuhiro Tsujikawa
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * In addition, as a special exception, the copyright holders give
 * permission to link the code of portions of this program with the
 * OpenSSL library under certain conditions as described in each
 * individual source file, and distribute linked combinations
 * including the two.
 * You must obey the GNU General Public License in all respects
 * for all of the code used other than OpenSSL.  If you modify
 * file(s) with this exception, you may extend this exception to your
 * version of the file(s), but you are not obligated to do so.  If you
 * do not wish to do so, delete this exception statement from your
 * version.  If you delete this exception statement from all source
 * files in the program, then also delete it here.
 */
/* copyright --> */
#include "Sqlite3BtProgressInfoFile.h"
#include "LegacyCheckpointImport.h"

#ifdef HAVE_SQLITE3

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef __MINGW32__
#  include <windows.h>
#else
#  include <sys/stat.h>
#  include <system_error>
#  include <thread>
#endif

#include <sqlite3.h>

#include "BitfieldMan.h"
#include "BtConstants.h"
#include "ContextAttribute.h"
#include "DlAbortEx.h"
#include "DownloadContext.h"
#include "DownloadFailureException.h"
#include "GroupId.h"
#include "MessageDigest.h"
#include "Option.h"
#include "Piece.h"
#include "PieceStorage.h"
#include "RequestGroup.h"
#include "Sqlite3PersistenceStore.h"
#include "fmt.h"
#include "a2functional.h"
#include "LogFactory.h"
#include "Logger.h"
#include "prefs.h"
#include "util.h"

#ifdef ENABLE_BITTORRENT
#  include "BtRuntime.h"
#  include "PeerStorage.h"
#  include "bittorrent_helper.h"
#endif

namespace aria2 {

namespace {

// RAII wrapper for sqlite3_stmt.
struct StmtGuard {
  sqlite3_stmt* stmt{nullptr};
  ~StmtGuard()
  {
    if (stmt) {
      sqlite3_finalize(stmt);
    }
  }
  operator sqlite3_stmt*() { return stmt; }
};

// Returns current Unix time in milliseconds.
int64_t currentUnixMs()
{
  return static_cast<int64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

// Serializes in-flight pieces into a byte vector using the same layout as the
// .aria2 trailer section (all integers in network byte order).
std::vector<unsigned char>
serializeInFlightPieces(const std::shared_ptr<PieceStorage>& pieceStorage)
{
  std::vector<unsigned char> buf;

  std::vector<std::shared_ptr<Piece>> inFlightPieces;
  inFlightPieces.reserve(pieceStorage->countInFlightPiece());
  pieceStorage->getInFlightPieces(inFlightPieces);

  uint32_t numNL = htonl(static_cast<uint32_t>(inFlightPieces.size()));
  const unsigned char* p = reinterpret_cast<const unsigned char*>(&numNL);
  buf.insert(buf.end(), p, p + sizeof(numNL));

  for (const auto& piece : inFlightPieces) {
    uint32_t indexNL = htonl(static_cast<uint32_t>(piece->getIndex()));
    uint32_t lengthNL = htonl(static_cast<uint32_t>(piece->getLength()));
    uint32_t bfLenNL =
        htonl(static_cast<uint32_t>(piece->getBitfieldLength()));

    p = reinterpret_cast<const unsigned char*>(&indexNL);
    buf.insert(buf.end(), p, p + sizeof(indexNL));

    p = reinterpret_cast<const unsigned char*>(&lengthNL);
    buf.insert(buf.end(), p, p + sizeof(lengthNL));

    p = reinterpret_cast<const unsigned char*>(&bfLenNL);
    buf.insert(buf.end(), p, p + sizeof(bfLenNL));

    const unsigned char* bf = piece->getBitfield();
    buf.insert(buf.end(), bf, bf + piece->getBitfieldLength());
  }

  return buf;
}

// A checkpoint is addressed by the output path, like the `.aria2` control
// file it replaces. out_path is NULL only on rows migrated from schema v2 and
// on downloads whose path is not resolved yet; both stay reachable by gid.
const char* const kUpsertByPathSql =
    "INSERT INTO task_progress"
    " (gid, out_path, ctrl_version, is_torrent, info_hash, piece_length,"
    "  total_length, upload_length, bitfield, in_flight_blob, digest,"
    "  updated_at)"
    " VALUES (?, ?, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
    " ON CONFLICT(out_path) DO UPDATE SET"
    "  gid            = excluded.gid,"
    "  ctrl_version   = excluded.ctrl_version,"
    "  is_torrent     = excluded.is_torrent,"
    "  info_hash      = excluded.info_hash,"
    "  piece_length   = excluded.piece_length,"
    "  total_length   = excluded.total_length,"
    "  upload_length  = excluded.upload_length,"
    "  bitfield       = excluded.bitfield,"
    "  in_flight_blob = excluded.in_flight_blob,"
    "  digest         = excluded.digest,"
    "  updated_at     = excluded.updated_at";

// Pathless rows have no unique key, so the gid's previous pathless row is
// dropped first (kDeletePathlessSql) and this is a plain insert.
const char* const kInsertPathlessSql =
    "INSERT INTO task_progress"
    " (gid, out_path, ctrl_version, is_torrent, info_hash, piece_length,"
    "  total_length, upload_length, bitfield, in_flight_blob, digest,"
    "  updated_at)"
    " VALUES (?, NULL, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?)";

const char* const kDeletePathlessSql =
    "DELETE FROM task_progress WHERE gid = ? AND out_path IS NULL";

// ?1 = out_path (may be NULL), ?2 = gid. A path-addressed row wins over a
// pathless one of the same gid.
const char* const kSelectSql =
    "SELECT is_torrent, info_hash, piece_length, total_length, upload_length,"
    "       bitfield, in_flight_blob"
    " FROM task_progress"
    " WHERE out_path = ?1 OR (out_path IS NULL AND gid = ?2)"
    " ORDER BY out_path IS NULL LIMIT 1";

const char* const kExistsSql =
    "SELECT 1 FROM task_progress"
    " WHERE out_path = ?1 OR (out_path IS NULL AND gid = ?2) LIMIT 1";

// Removing a path's checkpoint must also drop the gid's pathless row, or the
// gid fallback would resurrect it.
const char* const kDeleteSql =
    "DELETE FROM task_progress"
    " WHERE out_path = ?1 OR (out_path IS NULL AND gid = ?2)";

// Bound both the number of rows retained and the life of the sweep. The
// receipt for a pending or invalidated legacy import must remain intact.
const char* const kOrphanSql =
    "SELECT rowid, gid, out_path, updated_at, digest FROM task_progress p"
    " WHERE rowid > ? AND rowid <= ?"
    " AND NOT EXISTS (SELECT 1 FROM task WHERE gid=p.gid)"
    " AND NOT EXISTS (SELECT 1 FROM legacy_checkpoint_import"
    " WHERE target_path=p.out_path AND consumed<>1)"
    " ORDER BY rowid LIMIT 64";

const char* const kDeleteRowSql =
    "DELETE FROM task_progress WHERE rowid=? AND gid=? AND out_path IS ?"
    " AND updated_at=? AND digest=?"
    " AND NOT EXISTS (SELECT 1 FROM task WHERE gid=task_progress.gid)"
    " AND NOT EXISTS (SELECT 1 FROM legacy_checkpoint_import"
    " WHERE target_path=task_progress.out_path AND consumed<>1)";

const char* const kExistsByPathSql =
    "SELECT 1 FROM task_progress WHERE out_path = ? LIMIT 1";

const char* const kExistsByWindowsPathSql =
    "SELECT 1 FROM task_progress"
    " WHERE replace(out_path, '\\', '/') = ? COLLATE NOCASE LIMIT 1";

// Binds ?1 = out_path (NULL when unresolved) and ?2 = gid.
void bindIdentity(sqlite3_stmt* stmt, const std::string& outPath,
                  const std::string& gidHex)
{
  if (outPath.empty()) {
    sqlite3_bind_null(stmt, 1);
  }
  else {
    sqlite3_bind_text(stmt, 1, outPath.data(), outPath.size(), SQLITE_STATIC);
  }
  sqlite3_bind_text(stmt, 2, gidHex.data(), gidHex.size(), SQLITE_STATIC);
}

} // namespace

Sqlite3BtProgressInfoFile::Sqlite3BtProgressInfoFile(
    const std::shared_ptr<DownloadContext>& dctx,
    const std::shared_ptr<PieceStorage>& pieceStorage, const Option* option,
    Sqlite3PersistenceStore* store)
    : dctx_(dctx),
      pieceStorage_(pieceStorage),
      option_(option),
      store_(store)
{
  updateFilename();
}

Sqlite3BtProgressInfoFile::~Sqlite3BtProgressInfoFile() = default;

void Sqlite3BtProgressInfoFile::updateFilename()
{
  RequestGroup* rg = dctx_->getOwnerRequestGroup();
  if (rg) {
    gidHex_ = GroupId::toHex(rg->getGID());
  }
  else {
    A2_LOG_WARN("sqlite3-persistence: Sqlite3BtProgressInfoFile constructed"
                " without owning RequestGroup; gidHex remains empty");
  }
  outPath_ = dctx_->getBasePath();
  filename_ = "sqlite3://" + store_->path() + "#" + gidHex_;
}

bool Sqlite3BtProgressInfoFile::exists()
{
  StmtGuard stmt;
  sqlite3* db = store_->raw();
  if (sqlite3_prepare_v2(db, kExistsSql, -1, &stmt.stmt, nullptr) !=
      SQLITE_OK) {
    A2_LOG_WARN(fmt("sqlite3-persistence: prepare exists() failed: %s",
                    sqlite3_errmsg(db)));
    return false;
  }
  bindIdentity(stmt, outPath_, gidHex_);
  int rc = sqlite3_step(stmt);
  return rc == SQLITE_ROW;
}

void Sqlite3BtProgressInfoFile::save()
{
  if (legacyCheckpointPending(*store_, outPath_)) {
    throw DL_ABORT_EX(
        "Legacy checkpoint has not passed restoration identity checks");
  }
  bool isTorrent = false;
#ifdef ENABLE_BITTORRENT
  isTorrent = dctx_->hasAttribute(CTX_ATTR_BT);
#endif

  int64_t uploadLength = 0;
#ifdef ENABLE_BITTORRENT
  if (isTorrent && btRuntime_) {
    uploadLength = btRuntime_->getUploadLengthAtStartup() +
                   static_cast<int64_t>(
                       dctx_->getNetStat().getSessionUploadLength());
  }
#endif

  auto payload = serializeInFlightPieces(pieceStorage_);

  // Compute SHA1 dirty-skip digest.
  auto md = MessageDigest::sha1();
  uint32_t plNL =
      htonl(static_cast<uint32_t>(dctx_->getPieceLength()));
  uint64_t tlNL = hton64(static_cast<uint64_t>(dctx_->getTotalLength()));
  uint64_t ulNL = hton64(static_cast<uint64_t>(uploadLength));
  md->update(&plNL, sizeof(plNL));
  md->update(&tlNL, sizeof(tlNL));
  md->update(&ulNL, sizeof(ulNL));
  md->update(pieceStorage_->getBitfield(),
             pieceStorage_->getBitfieldLength());
  md->update(payload.data(), payload.size());
  auto digest = md->digest();

  if (digest == lastDigest_) {
    return;
  }

  A2_LOG_INFO(fmt("sqlite3-persistence: saving task_progress for gid=%s",
                  gidHex_.c_str()));

  sqlite3* db = store_->raw();

  store_->withTransaction([&]() {
    // A pathless row of this gid is either a schema-v2 leftover or an earlier
    // save made before the path resolved. Either way this save supersedes it.
    {
      StmtGuard del;
      if (sqlite3_prepare_v2(db, kDeletePathlessSql, -1, &del.stmt,
                             nullptr) != SQLITE_OK) {
        throw DL_ABORT_EX(fmt("sqlite3-persistence: prepare DELETE pathless"
                              " task_progress failed: %s",
                              sqlite3_errmsg(db)));
      }
      sqlite3_bind_text(del, 1, gidHex_.data(), gidHex_.size(), SQLITE_STATIC);
      if (sqlite3_step(del) != SQLITE_DONE) {
        throw DL_ABORT_EX(
            fmt("sqlite3-persistence: DELETE pathless task_progress failed: %s",
                sqlite3_errmsg(db)));
      }
    }

    const bool byPath = !outPath_.empty();
    StmtGuard stmt;
    if (sqlite3_prepare_v2(db, byPath ? kUpsertByPathSql : kInsertPathlessSql,
                           -1, &stmt.stmt, nullptr) != SQLITE_OK) {
      throw DL_ABORT_EX(fmt("sqlite3-persistence: prepare UPSERT task_progress"
                            " failed: %s",
                            sqlite3_errmsg(db)));
    }

    // The pathless statement has no out_path parameter, so every later
    // column shifts one place left.
    int col = 1;
    sqlite3_bind_text(stmt, col++, gidHex_.data(), gidHex_.size(),
                      SQLITE_STATIC);
    if (byPath) {
      sqlite3_bind_text(stmt, col++, outPath_.data(), outPath_.size(),
                        SQLITE_STATIC);
    }
    sqlite3_bind_int(stmt, col++, isTorrent ? 1 : 0);
#ifdef ENABLE_BITTORRENT
    if (isTorrent) {
      const unsigned char* infoHash = bittorrent::getInfoHash(dctx_);
      sqlite3_bind_blob(stmt, col++, infoHash, INFO_HASH_LENGTH,
                        SQLITE_STATIC);
    }
    else {
      sqlite3_bind_null(stmt, col++);
    }
#else
    sqlite3_bind_null(stmt, col++);
#endif
    sqlite3_bind_int64(stmt, col++,
                       static_cast<sqlite3_int64>(dctx_->getPieceLength()));
    sqlite3_bind_int64(stmt, col++,
                       static_cast<sqlite3_int64>(dctx_->getTotalLength()));
    sqlite3_bind_int64(stmt, col++, static_cast<sqlite3_int64>(uploadLength));
    sqlite3_bind_blob(stmt, col++, pieceStorage_->getBitfield(),
                      static_cast<int>(pieceStorage_->getBitfieldLength()),
                      SQLITE_STATIC);
    sqlite3_bind_blob(stmt, col++, payload.data(),
                      static_cast<int>(payload.size()), SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, col++, digest.data(),
                      static_cast<int>(digest.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, col++,
                       static_cast<sqlite3_int64>(currentUnixMs()));

    if (sqlite3_step(stmt) != SQLITE_DONE) {
      throw DL_ABORT_EX(
          fmt("sqlite3-persistence: UPSERT task_progress failed: %s",
              sqlite3_errmsg(db)));
    }
  });

  lastDigest_ = std::move(digest);
  A2_LOG_INFO(fmt("sqlite3-persistence: saved task_progress for gid=%s",
                  gidHex_.c_str()));
}

void Sqlite3BtProgressInfoFile::validateFileOpen(bool destructive)
{
  try {
    validateLegacyTorrentMetadata(*store_, gidHex_);
    if (!legacyCheckpointPending(*store_, outPath_)) {
      return;
    }
    if (destructive) {
      throw DL_ABORT_EX(
          "Legacy checkpoint refuses destructive payload restart");
    }
    consumeLegacyCheckpoint(*store_, outPath_, *dctx_);
  }
  catch (RecoverableException& e) {
    // Some callers validate before PieceStorage exists. Aborting only one
    // request there would repeatedly search for another URI without a
    // SegmentMan to detect that all requests failed. Reject the whole task.
    throw DOWNLOAD_FAILURE_EXCEPTION2("Legacy checkpoint restoration refused",
                                      e);
  }
}

void Sqlite3BtProgressInfoFile::load()
{
  consumeLegacyCheckpoint(*store_, outPath_, *dctx_);
  A2_LOG_INFO(fmt("sqlite3-persistence: loading task_progress for gid=%s",
                  gidHex_.c_str()));

  sqlite3* db = store_->raw();
  StmtGuard stmt;
  if (sqlite3_prepare_v2(db, kSelectSql, -1, &stmt.stmt, nullptr) !=
      SQLITE_OK) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: prepare SELECT task_progress failed: %s",
            sqlite3_errmsg(db)));
  }
  bindIdentity(stmt, outPath_, gidHex_);

  int rc = sqlite3_step(stmt);
  if (rc != SQLITE_ROW) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: no task_progress row for gid=%s",
            gidHex_.c_str()));
  }

  // Column 0: is_torrent
  bool storedIsTorrent = (sqlite3_column_int(stmt, 0) != 0);

  // Column 1: info_hash
  bool infoHashCheckEnabled = false;
#ifdef ENABLE_BITTORRENT
  if (storedIsTorrent && dctx_->hasAttribute(CTX_ATTR_BT)) {
    infoHashCheckEnabled = true;
  }
#endif

  if (infoHashCheckEnabled) {
#ifdef ENABLE_BITTORRENT
    const void* storedHash = sqlite3_column_blob(stmt, 1);
    int storedHashLen = sqlite3_column_bytes(stmt, 1);
    if (storedHashLen != INFO_HASH_LENGTH) {
      throw DL_ABORT_EX(
          fmt("sqlite3-persistence: invalid info_hash length: %d",
              storedHashLen));
    }
    const unsigned char* infoHash = bittorrent::getInfoHash(dctx_);
    if (memcmp(storedHash, infoHash, INFO_HASH_LENGTH) != 0) {
      throw DL_ABORT_EX(
          fmt("sqlite3-persistence: info hash mismatch. expected: %s,"
              " actual: %s",
              util::toHex(infoHash, INFO_HASH_LENGTH).c_str(),
              util::toHex(
                  static_cast<const unsigned char*>(storedHash),
                  static_cast<size_t>(storedHashLen))
                  .c_str()));
    }
#endif
  }

  // Column 2: piece_length
  int64_t pieceLength = sqlite3_column_int64(stmt, 2);
  if (pieceLength == 0) {
    throw DL_ABORT_EX("sqlite3-persistence: piece length must not be 0");
  }

  // Column 3: total_length
  int64_t totalLength = sqlite3_column_int64(stmt, 3);
  if (totalLength != dctx_->getTotalLength()) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: total length mismatch."
            " expected: %" PRId64 ", actual: %" PRId64 "",
            dctx_->getTotalLength(), totalLength));
  }

  // Column 4: upload_length
  int64_t uploadLength = sqlite3_column_int64(stmt, 4);
#ifdef ENABLE_BITTORRENT
  if (storedIsTorrent && btRuntime_) {
    btRuntime_->setUploadLengthAtStartup(uploadLength);
  }
#endif

  // Column 5: bitfield
  const void* bfData = sqlite3_column_blob(stmt, 5);
  int bfLen = sqlite3_column_bytes(stmt, 5);

  // Validate bitfield length.
  int64_t expectedBfLen =
      ((totalLength + pieceLength - 1) / pieceLength + 7) / 8;
  if (static_cast<int64_t>(bfLen) != expectedBfLen) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: bitfield length mismatch."
            " expected: %" PRId64 ", actual: %d",
            expectedBfLen, bfLen));
  }

  // Column 6: in_flight_blob
  const void* ifpData = sqlite3_column_blob(stmt, 6);
  int ifpLen = sqlite3_column_bytes(stmt, 6);

  // Copy data out before the statement is reset/finalized.
  auto savedBitfield = make_unique<unsigned char[]>(static_cast<size_t>(bfLen));
  if (bfData && bfLen > 0) {
    memcpy(savedBitfield.get(), bfData, static_cast<size_t>(bfLen));
  }
  std::vector<unsigned char> ifpBuf;
  if (ifpData && ifpLen > 0) {
    const unsigned char* p = static_cast<const unsigned char*>(ifpData);
    ifpBuf.assign(p, p + static_cast<size_t>(ifpLen));
  }

  // Done reading from the row; finalize early so we can mutate piece storage.
  sqlite3_finalize(stmt.stmt);
  stmt.stmt = nullptr;

  if (pieceLength == static_cast<int64_t>(dctx_->getPieceLength())) {
    pieceStorage_->setBitfield(savedBitfield.get(),
                               static_cast<size_t>(bfLen));

    // Decode the in-flight blob.
    const unsigned char* cur = ifpBuf.data();
    const unsigned char* end = cur + ifpBuf.size();

    auto readU32 = [&](uint32_t& out) -> bool {
      if (end - cur < static_cast<ptrdiff_t>(sizeof(uint32_t))) {
        return false;
      }
      uint32_t v;
      memcpy(&v, cur, sizeof(v));
      cur += sizeof(v);
      out = ntohl(v);
      return true;
    };

    uint32_t numInFlightPiece = 0;
    if (!readU32(numInFlightPiece)) {
      // Empty or truncated blob — treat as zero in-flight pieces.
      A2_LOG_INFO(fmt("sqlite3-persistence: loaded task_progress for gid=%s",
                      gidHex_.c_str()));
      return;
    }

    std::vector<std::shared_ptr<Piece>> inFlightPieces;
    inFlightPieces.reserve(numInFlightPiece);

    while (numInFlightPiece--) {
      uint32_t index, length, pieceBfLen;
      if (!readU32(index) || !readU32(length) || !readU32(pieceBfLen)) {
        throw DL_ABORT_EX(
            "sqlite3-persistence: truncated in_flight_blob");
      }
      if (!(index < dctx_->getNumPieces())) {
        throw DL_ABORT_EX(
            fmt("sqlite3-persistence: piece index out of range: %u", index));
      }
      if (!(static_cast<int64_t>(length) <=
            static_cast<int64_t>(dctx_->getPieceLength()))) {
        throw DL_ABORT_EX(
            fmt("sqlite3-persistence: piece length out of range: %u", length));
      }
      auto piece = std::make_shared<Piece>(index, length);
      if (piece->getBitfieldLength() != pieceBfLen) {
        throw DL_ABORT_EX(
            fmt("sqlite3-persistence: piece bitfield length mismatch."
                " expected: %lu actual: %u",
                static_cast<unsigned long>(piece->getBitfieldLength()),
                pieceBfLen));
      }
      if (end - cur < static_cast<ptrdiff_t>(pieceBfLen)) {
        throw DL_ABORT_EX(
            "sqlite3-persistence: truncated in_flight_blob (bitfield)");
      }
      auto pieceBf = make_unique<unsigned char[]>(pieceBfLen);
      memcpy(pieceBf.get(), cur, pieceBfLen);
      cur += pieceBfLen;
      piece->setBitfield(pieceBf.get(), pieceBfLen);
      piece->setHashType(dctx_->getPieceHashType());
      inFlightPieces.push_back(piece);
    }
    pieceStorage_->addInFlightPiece(inFlightPieces);
  }
  else {
    // Piece length changed — convert bitfield, no in-flight pieces.
    // Parse the in-flight piece count to detect if there is any progress.
    uint32_t numInFlightPiece = 0;
    if (ifpBuf.size() >= sizeof(uint32_t)) {
      memcpy(&numInFlightPiece, ifpBuf.data(), sizeof(numInFlightPiece));
      numInFlightPiece = ntohl(numInFlightPiece);
    }
    BitfieldMan src(static_cast<int32_t>(pieceLength), totalLength);
    src.setBitfield(savedBitfield.get(), static_cast<size_t>(bfLen));
    if ((src.getCompletedLength() || numInFlightPiece) &&
        !option_->getAsBool(PREF_ALLOW_PIECE_LENGTH_CHANGE)) {
      throw DOWNLOAD_FAILURE_EXCEPTION2(
          "WARNING: Detected a change in piece length. You can proceed with"
          " --allow-piece-length-change=true, but you may lose some download"
          " progress.",
          error_code::PIECE_LENGTH_CHANGED);
    }
    BitfieldMan dest(dctx_->getPieceLength(), totalLength);
    util::convertBitfield(&dest, &src);
    pieceStorage_->setBitfield(dest.getBitfield(), dest.getBitfieldLength());
  }
  A2_LOG_INFO(fmt("sqlite3-persistence: loaded task_progress for gid=%s",
                  gidHex_.c_str()));
}

void Sqlite3BtProgressInfoFile::removeFile()
{
  if (legacyCheckpointPending(*store_, outPath_)) {
    throw DL_ABORT_EX("Legacy checkpoint refuses destructive progress removal");
  }
  sqlite3* db = store_->raw();
  StmtGuard stmt;
  if (sqlite3_prepare_v2(db, kDeleteSql, -1, &stmt.stmt, nullptr) !=
      SQLITE_OK) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: prepare DELETE task_progress failed: %s",
            sqlite3_errmsg(db)));
  }
  bindIdentity(stmt, outPath_, gidHex_);
  if (sqlite3_step(stmt) != SQLITE_DONE) {
    throw DL_ABORT_EX(
        fmt("sqlite3-persistence: DELETE task_progress failed: %s",
            sqlite3_errmsg(db)));
  }
}

bool Sqlite3BtProgressInfoFile::existsForPath(Sqlite3PersistenceStore& store,
                                              const std::string& path,
                                              bool windowsPaths)
{
  sqlite3* db = store.raw();
  StmtGuard stmt;
  if (sqlite3_prepare_v2(db,
                         windowsPaths ? kExistsByWindowsPathSql
                                      : kExistsByPathSql,
                         -1, &stmt.stmt, nullptr) != SQLITE_OK) {
    throw DL_ABORT_EX(fmt("sqlite3-persistence: prepare checkpoint lookup"
                          " failed: %s",
                          sqlite3_errmsg(db)));
  }
  std::string key = path;
  if (windowsPaths) {
    std::replace(key.begin(), key.end(), '\\', '/');
  }
  sqlite3_bind_text(stmt, 1, key.data(), key.size(), SQLITE_TRANSIENT);
  return sqlite3_step(stmt) == SQLITE_ROW;
}

namespace {
bool confirmedMissing(const std::string& path)
{
  if (path.empty() || path.find('\0') != std::string::npos) {
    return false;
  }
#ifdef __MINGW32__
  // _wstat maps several network failures to ENOENT. Only a missing leaf,
  // not a missing share, directory or drive, permits reclamation.
  const auto wide = utf8ToWPath(path);
  if (GetFileAttributesW(wide.c_str()) != INVALID_FILE_ATTRIBUTES ||
      GetLastError() != ERROR_FILE_NOT_FOUND) {
    return false;
  }
  const auto slash = wide.find_last_of(L"\\/");
  if (slash == std::wstring::npos) {
    return false;
  }
  const auto parent = wide.substr(0, slash + 1);
  const auto attrs = GetFileAttributesW(parent.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
#else
  // lstat preserves dangling symlinks. Keep the checkpoint when a mount
  // or parent directory is inaccessible, including a missing mount point.
  struct stat st;
  if (lstat(path.c_str(), &st) == 0 || errno != ENOENT) {
    return false;
  }
  const auto slash = path.rfind('/');
  if (slash == std::string::npos) {
    return false;
  }
  const auto parent = path.substr(0, slash ? slash : 1);
  return stat(parent.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}
} // namespace

void Sqlite3CheckpointPruner::retireMissingImports(Sqlite3PersistenceStore& store)
{
  // A terminally invalidated import still blocks a fresh download if its
  // original checkpoint survives. Restrict synchronous probes to those
  // receipts, leaving ordinary paths and pending imports out of startup.
  auto* db = store.raw();
  const char* candidates =
      " FROM legacy_checkpoint_import i JOIN task_progress p"
      " ON p.out_path=i.target_path AND p.gid=i.gid"
      " AND p.digest=i.progress_digest AND p.updated_at=i.created_at"
      " WHERE i.consumed=2 AND p.is_torrent=0"
      " AND NOT EXISTS (SELECT 1 FROM task WHERE gid=p.gid)";
  struct Claim {
    std::string target;
    std::string token;
    sqlite3_int64 rowid;
  };
  std::vector<Claim> missing;
  {
    StmtGuard stmt;
    auto sql = std::string("SELECT i.target_path, i.token, p.rowid") + candidates;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt.stmt, nullptr) !=
        SQLITE_OK) {
      throw DL_ABORT_EX("Cannot read invalidated legacy checkpoints");
    }
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      const auto* path = sqlite3_column_text(stmt, 0);
      const auto* token = sqlite3_column_text(stmt, 1);
      if (path && token) {
        std::string target(reinterpret_cast<const char*>(path),
                           sqlite3_column_bytes(stmt, 0));
        if (confirmedMissing(target)) {
          missing.push_back({std::move(target),
                             reinterpret_cast<const char*>(token),
                             sqlite3_column_int64(stmt, 2)});
        }
      }
    }
    if (rc != SQLITE_DONE) {
      throw DL_ABORT_EX("Cannot enumerate invalidated legacy checkpoints");
    }
  }
  if (missing.empty()) {
    return;
  }
  // Keep the consumed receipt. Recheck the original claim inside the
  // transaction, without holding the writer lock during filesystem IO.
  store.withTransaction([&]() {
    StmtGuard del;
    auto sql = std::string("DELETE FROM task_progress WHERE rowid IN"
                           " (SELECT p.rowid") + candidates +
               " AND i.target_path=? AND i.token=? AND p.rowid=?)";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &del.stmt, nullptr) != SQLITE_OK) {
      throw DL_ABORT_EX("Cannot prepare legacy checkpoint retirement");
    }
    for (const auto& claim : missing) {
      if (!legacyCheckpointPending(store, claim.target)) {
        continue;
      }
      sqlite3_reset(del);
      sqlite3_bind_text(del, 1, claim.target.data(), claim.target.size(),
                        SQLITE_STATIC);
      sqlite3_bind_text(del, 2, claim.token.data(), claim.token.size(),
                        SQLITE_STATIC);
      sqlite3_bind_int64(del, 3, claim.rowid);
      if (sqlite3_step(del) != SQLITE_DONE) {
        throw DL_ABORT_EX("Cannot retire missing legacy checkpoint");
      }
    }
  });
}

struct Sqlite3CheckpointPruner::Batch {
  struct Entry {
    int64_t rowid;
    std::string gid;
    std::string path;
    int64_t updated;
    std::string digest;
    bool pathless;
    bool remove;
  };
  std::vector<Entry> rows;
  std::atomic<bool> done{false};

  static void probe(std::shared_ptr<Batch> batch)
  {
    // The worker owns only its snapshot. A blocked filesystem call can
    // safely outlive the engine and never holds a read transaction.
    for (auto& row : batch->rows) {
      if (batch.use_count() == 1) {
        return;
      }
      try {
        row.remove = row.pathless || confirmedMissing(row.path);
      }
      catch (...) {
        // An unreadable or malformed path is not evidence of deletion.
      }
    }
    batch->done.store(true);
  }

#ifdef __MINGW32__
  static DWORD WINAPI run(void* arg)
  {
    std::unique_ptr<std::shared_ptr<Batch>> batch(
        static_cast<std::shared_ptr<Batch>*>(arg));
    probe(std::move(*batch));
    return 0;
  }
#endif
  static bool launch(const std::shared_ptr<Batch>& batch)
  {
#ifdef __MINGW32__
    // The win32 MinGW runtime does not always provide std::thread.
    auto arg = new std::shared_ptr<Batch>(batch);
    if (!QueueUserWorkItem(run, arg, WT_EXECUTELONGFUNCTION)) {
      delete arg;
      return false;
    }
#else
    try {
      std::thread(probe, batch).detach();
    }
    catch (const std::system_error&) {
      return false;
    }
#endif
    return true;
  }

  void apply(Sqlite3PersistenceStore& store)
  {
    if (std::none_of(rows.begin(), rows.end(),
                     [](const Entry& row) { return row.remove; })) {
      return;
    }
    store.withTransaction([&]() {
      StmtGuard del;
      if (sqlite3_prepare_v2(store.raw(), kDeleteRowSql, -1, &del.stmt,
                             nullptr) != SQLITE_OK) {
        throw DL_ABORT_EX("Cannot prepare checkpoint reclamation");
      }
      for (const auto& row : rows) {
        if (!row.remove) {
          continue;
        }
        sqlite3_reset(del);
        sqlite3_bind_int64(del, 1, row.rowid);
        sqlite3_bind_text(del, 2, row.gid.data(), row.gid.size(), SQLITE_STATIC);
        if (row.pathless) {
          sqlite3_bind_null(del, 3);
        }
        else {
          sqlite3_bind_text(del, 3, row.path.data(), row.path.size(),
                            SQLITE_STATIC);
        }
        sqlite3_bind_int64(del, 4, row.updated);
        sqlite3_bind_blob(del, 5, row.digest.data(), row.digest.size(),
                          SQLITE_STATIC);
        if (sqlite3_step(del) != SQLITE_DONE) {
          throw DL_ABORT_EX("Cannot reclaim defunct checkpoint");
        }
      }
    });
  }
};

bool Sqlite3CheckpointPruner::poll(Sqlite3PersistenceStore& store)
{
  auto* db = store.raw();
  if (batch_) {
    if (!batch_->done.load()) {
      return false;
    }
    batch_->apply(store);
    batch_.reset();
    if (cursor_ >= lastRow_) {
      return true;
    }
  }
  else {
    StmtGuard last;
    if (sqlite3_prepare_v2(db, "SELECT max(rowid) FROM task_progress", -1,
                           &last.stmt, nullptr) != SQLITE_OK ||
        sqlite3_step(last) != SQLITE_ROW) {
      return true;
    }
    lastRow_ = sqlite3_column_int64(last, 0);
  }
  auto batch = std::make_shared<Batch>();
  {
    StmtGuard stmt;
    if (sqlite3_prepare_v2(db, kOrphanSql, -1, &stmt.stmt, nullptr) !=
        SQLITE_OK) {
      return true;
    }
    sqlite3_bind_int64(stmt, 1, cursor_);
    sqlite3_bind_int64(stmt, 2, lastRow_);
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      const auto text = [&](int col) {
        auto value = sqlite3_column_text(stmt, col);
        return value ? std::string(reinterpret_cast<const char*>(value),
                                   sqlite3_column_bytes(stmt, col))
                     : std::string{};
      };
      cursor_ = sqlite3_column_int64(stmt, 0);
      const bool pathless = sqlite3_column_type(stmt, 2) == SQLITE_NULL;
      const auto* digest =
          static_cast<const char*>(sqlite3_column_blob(stmt, 4));
      std::string bytes;
      if (digest) {
        bytes.assign(digest, sqlite3_column_bytes(stmt, 4));
      }
      batch->rows.push_back({cursor_, text(1), text(2),
                             sqlite3_column_int64(stmt, 3), std::move(bytes),
                             pathless, false});
    }
    if (rc != SQLITE_DONE || batch->rows.empty()) {
      return true;
    }
  }
  batch_ = std::move(batch);
  return !Batch::launch(batch_);
}

#ifdef ENABLE_BITTORRENT
void Sqlite3BtProgressInfoFile::setBtRuntime(
    const std::shared_ptr<BtRuntime>& btRuntime)
{
  btRuntime_ = btRuntime;
}

void Sqlite3BtProgressInfoFile::setPeerStorage(
    const std::shared_ptr<PeerStorage>& peerStorage)
{
  peerStorage_ = peerStorage;
}
#endif

} // namespace aria2

#endif // HAVE_SQLITE3
