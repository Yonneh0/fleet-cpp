// src/gitcore/objectstore.h — the one object read every road walks.
//
// A repository that was cloned or fetched keeps most of its history in
// packs, and a loose-only reader is a reader that lies by omission: the day
// a pull packed the HEAD tree, every history road behind it went blind. This
// unit is the single source of that law — loose first, then every pack the
// objects directory holds — so the pack walk has one implementation and not
// a second one per door. The pack set is cached per objects directory and
// re-listed on every miss, so a pack that arrives later (a fetch, a gc) is
// found without a restart.
#ifndef OLS_GITCORE_OBJECTSTORE_H
#define OLS_GITCORE_OBJECTSTORE_H

#include <string>

#include "gitcore/objects.h"

namespace ols::gitcore {

// The object `id`, read loose-first and then from the packs: true with the
// object in `out`, or false with `why` naming why neither road answered.
bool readObjectAny(const std::string& objectsDir, const ObjectId& id, LooseObject& out,
                   std::string& why);

} // namespace ols::gitcore

#endif // OLS_GITCORE_OBJECTSTORE_H