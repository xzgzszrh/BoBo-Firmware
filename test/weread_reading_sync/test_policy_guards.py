"""Offline source-level regression checks for reading-time refusal guards."""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src" / "activities" / "weread"


def read(name):
    return (SOURCE / name).read_text(encoding="utf-8")


def between(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start)]


def compact(text):
    return re.sub(r"\s+", " ", text)


class ReadingTimeGuardTests(unittest.TestCase):
    def test_compatibility_entry_rejects_before_transfer(self):
        report = between(read("WeReadCompatibilitySync.cpp"), "Outcome report(", "Result addToShelf(")
        guard = "if (!WeReadReadingTimePolicy::allowsReport(seconds)) return {Result::UnsupportedApi, false};"
        self.assertIn(guard, compact(report))
        self.assertLess(report.index("allowsReport(seconds)"), report.index("return transfer("))

    def test_compatibility_transfer_rejects_before_context_network(self):
        transfer = between(read("WeReadCompatibilitySync.cpp"), "Outcome transfer(", "Outcome report(")
        self.assertLess(transfer.index("allowsReport(seconds)"), transfer.index("WeReadStore::loadSession"))
        self.assertLess(transfer.index("allowsReport(seconds)"), transfer.index("const auto loaded = context("))

    def test_compatibility_rechecks_at_actual_send(self):
        send = between(read("WeReadCompatibilitySync.cpp"), "auto send =", "if (!cached.entered)")
        self.assertRegex(
            send,
            r"if \(!WeReadReadingTimePolicy::allowsReport\(seconds\)\) "
            r"return \{Result::UnsupportedApi, false\};\s*"
            r"const auto sent = WeReadHttpClient::request\(",
        )

    def test_native_entry_rejects_before_payload_or_authentication(self):
        report = read("WeReadNativeRead.cpp").split("Result report(", 1)[1]
        guard = "if (!WeReadReadingTimePolicy::allowsReport(readingSeconds)) return Result::UnsupportedApi;"
        self.assertIn(guard, compact(report))
        self.assertLess(report.index("allowsReport(readingSeconds)"), report.index("JsonDocument payload;"))
        self.assertIn("expectedOwner, nullptr, false, readingSeconds)", compact(report))

    def test_native_rechecks_at_send_and_preserves_duration_on_retry(self):
        native = read("WeReadNativeRead.cpp")
        request = between(native, "Result request(", "std::string deviceLoginPath(")
        self.assertRegex(
            request,
            r"if \(!WeReadReadingTimePolicy::allowsReport\(reportSeconds\)\) "
            r"return Result::UnsupportedApi;\s*"
            r"const auto result = WeReadHttpClient::request\(",
        )
        authenticated = compact(between(native, "Result authenticatedRequest(", "bool cachedProfile("))
        for session in ("bound", "native"):
            self.assertIn(
                f"request(path, body, response, {session}.get(), progress, statusOnly, reportSeconds)",
                authenticated,
            )

    def test_diagnostic_verification_rejects_before_storage_or_network(self):
        sync = read("WeReadReadingSync.cpp")
        verification = between(sync, "bool verifyCompatibility(", "bool synchronize(")
        self.assertIn(
            "if (!WeReadReadingTimePolicy::allowsReport(seconds)) { state.store(Status::Unsupported); return false; }",
            compact(verification),
        )
        self.assertLess(verification.index("allowsReport(seconds)"), verification.index("makeUniqueNoThrow"))
        self.assertIn(
            "syncOne(*record, nullptr, std::min<uint32_t>(300, seconds));",
            compact(verification),
        )

    def test_zero_duration_diagnostic_cannot_reconcile_uncertain_time(self):
        sync = read("WeReadReadingSync.cpp")
        single = compact(between(sync, "bool syncOne(", "void begin("))
        self.assertIn(
            "bool syncOne(Ledger& record, const std::atomic<bool>* cancelled, uint32_t limit = 300)",
            single,
        )
        self.assertNotIn("verification", single)
        position_only = (
            "if (!WeReadReadingTimePolicy::transportAvailable()) "
            "return reconcile(record, remote, cancelled);"
        )
        self.assertIn(position_only, single)
        self.assertLess(single.index(position_only), single.index("if (record.inFlight)"))
        self.assertLess(single.index(position_only), single.index("commitFlight(record, true)"))
        self.assertLess(single.index("allowsReport(record.flightSeconds)"), single.index("commitFlight(record, false)"))
        position = between(sync, "bool reconcile(", "bool syncOne(")
        self.assertNotIn("commitFlight", position)
        self.assertNotIn("acknowledge(", position)

    def test_queue_uses_central_availability(self):
        sync = compact(read("WeReadReadingSync.cpp"))
        self.assertNotIn("COMPATIBILITY_DURATION_VERIFIED", sync)
        self.assertIn("WeReadReadingTimePolicy::transportAvailable() && secondsPending.load()", sync)
        self.assertIn("uploadable(*record, WeReadReadingTimePolicy::transportAvailable())", sync)
        self.assertIn("Status::TimePending", sync)


if __name__ == "__main__":
    unittest.main()
