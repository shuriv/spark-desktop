#pragma once

#include "spark/spark_types.h"

namespace Main {
class Session;
}

namespace Spark {
void sessionStarted(Main::Session *session);
void sessionFinished(AccountId accountId);
void privacyModeChanged(bool active);
}
