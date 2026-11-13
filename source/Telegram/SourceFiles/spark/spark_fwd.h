#pragma once

#include <cstdint>

namespace Spark {

using AccountId = std::int64_t;
using PeerId = std::int64_t;
using MsgId = std::int64_t;
using TopicRootId = std::int64_t;
using SenderId = std::int64_t;
using StoryId = std::int32_t;
using TimeId = std::int64_t;
using RowId = std::int64_t;

struct MessageSnapshot;
struct DeletedRecord;
struct EditedRevision;
struct SearchHit;

}
