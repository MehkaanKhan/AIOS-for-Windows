#include <string>

#include "check.h"
#include "common/handle.h"
#include "common/types.h"

int main() {
    Request r;
    r.cmd = "run";
    r.args.emplace("arg", "first");
    r.args.emplace("program", "x.exe");
    r.args.emplace("arg", "second");
    CHECK(r.get("program") == "x.exe");
    CHECK(r.get("missing", "default") == "default");
    CHECK(r.get("arg") == "first");
    auto range = r.args.equal_range("arg");
    CHECK(std::next(range.first)->second == "second");

    CHECK(std::string(toString(ErrorCode::StaleTarget)) == "STALE_TARGET");
    CHECK(Response::error(ErrorCode::AccessDenied, "no", 5).win32 == 5);
    CHECK(Response::confirm("sure?", 42).ctime == 42);

    HANDLE raw = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD flags = 0;
    {
        Handle a(raw);
        Handle b(std::move(a));
        CHECK(!a && b.get() == raw);
        CHECK(GetHandleInformation(raw, &flags));
    }
    CHECK(!GetHandleInformation(raw, &flags));  // closed once b went out of scope
    CHECK(!Handle(INVALID_HANDLE_VALUE));
    return finish();
}
