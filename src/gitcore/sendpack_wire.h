// src/gitcore/sendpack_wire.h — the client half of the push wire.
//
// receive.cpp and serve_receive.cpp stand the server half: the command
// section, the pack behind it, the answers. This unit stands the other
// half of the same bytes and nothing else. It opens no socket, opens no
// repository, and asks nothing of how the bytes got here: the command
// section a send-pack POST opens with, and the delta set the pack behind
// that section has to carry.
//
// The command argument mirrors the one receive.cpp parses
// (receive.cpp:1017 ": '<old-oid> <new-oid> <name>'"): the id the remote
// holds today — the zeros of nothing for a brand-new ref — the id it will
// hold after, and the ref name. One pkt line per move, then the flush,
// because a flush-only section is the shape serve_receive.cpp answers with
// "no commands to answer" (serve_receive.cpp:332).
//
// The delta set walks the object store through objectstore.h's one read
// (loose first, then every pack the objects directory holds), so a packed
// history deltas as well as a loose one. Objects reachable from the old
// tips are the exclusion set: what the remote already holds stays home.
//
// Nothing here throws. A tip that does not parse, an object neither road
// holds, a tree that does not stand are a refusal that names why.
#ifndef OLS_GITCORE_SENDPACK_WIRE_H
#define OLS_GITCORE_SENDPACK_WIRE_H

#include <cstdint>
#include <string>
#include <vector>

#include "gitcore/packfile.h"

namespace ols {
namespace gitcore {

// One ref move as the command section states it: what the remote holds
// today, what it will hold after, and the ref name between them.
struct SendPackMove {
  std::string old_id;
  std::string new_id;
  std::string name;
};

// The command section: one pkt line per move, then the flush. An empty move
// list is refused — a push with nothing to move is not a section to send.
bool sendPackCommandSection(const std::vector<SendPackMove>& moves, std::vector<std::uint8_t>& out,
                            std::string& error);

// The delta set for a push: every object reachable from `new_tips` and not
// reachable from `old_tips`, in the order the walk meets them, each as the
// LooseForPack writePack takes. `old_tips` may be empty: everything then
// stands as new. The walk reads through objectstore, so packs stand in, not
// only loose objects.
bool sendPackDelta(const std::string& objects_dir, const std::vector<std::string>& new_tips,
                   const std::vector<std::string>& old_tips, std::vector<LooseForPack>& out,
                   std::string& error);

// One receive-pack answer, read the way receive.cpp's reportStatus writes it:
// an unpack line first, then one line per ref the commands moved. A refused
// ref is a line in the report, never a status (serve_receive.cpp:14-15).
struct SendPackReport {
  bool unpack_ok{false};
  std::string unpack_reason;
  std::vector<std::pair<std::string, std::string>> refs; // ref name, then ok/ng with reason
};

// Read the answer bytes. A line that is not an unpack line or a ref line is a
// refusal naming the line; an answer with no unpack line is the same.
bool readSendPackReport(const std::uint8_t* bytes, std::size_t count, SendPackReport& out,
                        std::string& error);

// The whole request body a receive-pack POST carries: the command section,
// then the pack of the delta set, in the order serve_receive.cpp reads them
// (commands to the flush, then everything after it as the pack). The tips
// decide the pack; the moves decide the section; the caller states both.
bool sendPackBody(const std::string& objects_dir, const std::vector<SendPackMove>& moves,
                  const std::vector<std::string>& new_tips,
                  const std::vector<std::string>& old_tips, std::vector<std::uint8_t>& out,
                  std::string& error);

} // namespace gitcore
} // namespace ols

#endif // OLS_GITCORE_SENDPACK_WIRE_H