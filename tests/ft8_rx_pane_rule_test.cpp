#include "models/Ft8RxPaneRule.h"

#include <cstdio>

// The Rx Frequency pane's rule (WSJT-X mainwindow.cpp ~7268-7344): addressed to
// us, or within 10 Hz of the Rx offset.

namespace {

using AetherSDR::Ft8Message;
using AetherSDR::Ft8RxPaneRule;

int fail(const char* message)
{
    std::fprintf(stderr, "ft8_rx_pane_rule_test: %s\n", message);
    return 1;
}

#define CHECK(cond, msg) do { if (!(cond)) return fail(msg); } while (0)

} // namespace

int main()
{
    const QString me = QStringLiteral("K5PTB");

    // The frequency clause: 10 Hz is in, 11 Hz is out, both sides.
    CHECK(Ft8RxPaneRule::shows(QStringLiteral("CQ W1AW FN31"), me, 1510, 1500), "10 Hz above is in");
    CHECK(Ft8RxPaneRule::shows(QStringLiteral("CQ W1AW FN31"), me, 1490, 1500), "10 Hz below is in");
    CHECK(Ft8RxPaneRule::shows(QStringLiteral("CQ W1AW FN31"), me, 1500, 1500), "on the offset is in");
    CHECK(!Ft8RxPaneRule::shows(QStringLiteral("CQ W1AW FN31"), me, 1511, 1500), "11 Hz above is out");
    CHECK(!Ft8RxPaneRule::shows(QStringLiteral("CQ W1AW FN31"), me, 1489, 1500), "11 Hz below is out");

    // Messages to me, anywhere in the passband.
    CHECK(Ft8RxPaneRule::shows(QStringLiteral("K5PTB W1AW -10"), me, 400, 1500), "to me, far away");
    CHECK(Ft8RxPaneRule::forUs(QStringLiteral("K5PTB W1AW RR73"), me), "to me");
    CHECK(Ft8RxPaneRule::forUs(QStringLiteral("<K5PTB> W1AW -10"), me), "hashed form of my call");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("W1AW K5PTB -10"), me), "from me is not for us");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("CQ K5PTB EM13"), me), "my CQ is not for us");
    CHECK(!Ft8RxPaneRule::shows(QStringLiteral("W1AW K5PTB -10"), me, 400, 1500), "from me, far away, is out");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("K5PTB"), me), "a single word is not for us");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("K5PTBX W1AW -10"), me), "a longer call is not mine");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("K5PTB W1AW -10"), QString()), "no call set");

    // A call with a prefix or suffix matches only whole.
    const QString compound = QStringLiteral("W1/K5PTB");
    CHECK(Ft8RxPaneRule::forUs(QStringLiteral("W1/K5PTB W1AW -10"), compound), "compound call, whole");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("K5PTB W1AW -10"), compound), "compound call, base only");
    CHECK(!Ft8RxPaneRule::forUs(QStringLiteral("W2/K5PTB W1AW -10"), compound), "another prefix");

    // The base call is the later of two parts as long, as in WSJT-X.
    CHECK(Ft8Message::baseCall(QStringLiteral("VP2E/W1AW")) == QStringLiteral("W1AW"), "a prefix as long as the call");
    CHECK(Ft8Message::baseCall(QStringLiteral("W1/K5PTB/P")) == me, "a short prefix and a suffix");

    // A Hound's pane takes only what is for it; a Fox's only the Hounds' reports (7306-7309).
    return 0;
}
