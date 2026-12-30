#include "check.h"
#include "ipc/message.h"

#include <iterator>

namespace {

ErrorCode decode(const std::string& text) {
    Request request;
    std::string error;
    return decodeRequest(text, request, error);
}

void requestRoundTrip() {
    Request in{"run", {{"program", "C:\\My Files\\a=b.exe"}, {"arg", "first"}, {"arg", ""},
                       {"arg", "\xC3\xA9t\xC3\xA9"}}};
    std::string text, error;
    CHECK(encodeRequest(in, text, error) == ErrorCode::Ok);
    Request out;
    CHECK(decodeRequest(text, out, error) == ErrorCode::Ok);
    CHECK(out.cmd == in.cmd);
    CHECK(out.args == in.args);  // same values, and repeated keys in the same order
}

void badRequests() {
    CHECK(decode("") == ErrorCode::BadRequest);
    CHECK(decode("cmd=ps\n") == ErrorCode::BadRequest);            // no version
    CHECK(decode("v=2\ncmd=ps\n") == ErrorCode::BadRequest);       // wrong version
    CHECK(decode("v=1\n") == ErrorCode::BadRequest);               // no command
    CHECK(decode("v=1\ncmd=\n") == ErrorCode::BadRequest);
    CHECK(decode("v=1\ncmd=ps\ncmd=kill\n") == ErrorCode::BadRequest);
    CHECK(decode("v=1\ncmd=ps\nno equals sign\n") == ErrorCode::BadRequest);
    CHECK(decode("v=1\ncmd=ps\n=value\n") == ErrorCode::BadRequest);
    CHECK(decode("v=1\ncmd=ps\nx=a\tb\n") == ErrorCode::BadRequest);  // control character
    CHECK(decode("v=1\ncmd=\xFF\xFE\n") == ErrorCode::BadRequest);    // not UTF-8
    CHECK(decode(std::string("v=1\ncmd=p\0s\n", 11)) == ErrorCode::BadRequest);

    std::string text, error;
    CHECK(encodeRequest({"run", {{"arg", "a\ncmd=kill"}}}, text, error) == ErrorCode::BadRequest);
    CHECK(encodeRequest({"run", {{"cmd", "kill"}}}, text, error) == ErrorCode::BadRequest);
}

void sizeLimit() {
    const std::string start = "v=1\ncmd=ps\nx=";
    std::string exact = start + std::string(kMaxMessage - start.size(), 'a');
    CHECK(decode(exact) == ErrorCode::Ok);
    CHECK(decode(exact + "a") == ErrorCode::TooLarge);

    std::string text, error;
    CHECK(encodeRequest({"ps", {{"x", std::string(kMaxMessage, 'a')}}}, text, error) ==
          ErrorCode::TooLarge);
}

void responseRoundTrip() {
    Response in = Response::confirm("Terminate x.exe?", 134110385201234567ULL);
    in.win32 = 5;
    in.body = "line 1\n\nline 3\n";
    auto frames = encodeResponse(in);
    CHECK(frames.size() == 1);
    Response out;
    CHECK(decodeResponse(frames[0], out));
    CHECK(out.status == in.status && out.code == in.code);
    CHECK(out.win32 == in.win32 && out.ctime == in.ctime);
    CHECK(out.message == in.message && out.body == in.body);

    for (int i = 0; i <= static_cast<int>(ErrorCode::OsError); ++i) {
        ErrorCode code = static_cast<ErrorCode>(i);
        CHECK(decodeResponse(encodeResponse(Response::error(code, "x"))[0], out) && out.code == code);
    }
    // A line break in the message must not create extra header lines.
    CHECK(decodeResponse(encodeResponse(Response::ok("a\nstatus=ERR"))[0], out));
    CHECK(out.status == Status::Ok && out.message == "a status=ERR");

    CHECK(!decodeResponse("", out));
    CHECK(!decodeResponse("status=OK\ncode=OK\n", out));       // header never ends
    CHECK(!decodeResponse("status=MAYBE\ncode=OK\n\n", out));
    CHECK(!decodeResponse("status=OK\ncode=OK\nwin32=5x\n\n", out));
}

void longBody(const std::string& body) {
    auto frames = encodeResponse(Response::ok("list", body));
    CHECK(frames.size() > 1);
    std::string joined;
    for (size_t i = 0; i < frames.size(); ++i) {
        Response part;
        CHECK(frames[i].size() <= kMaxMessage);
        CHECK(decodeResponse(frames[i], part));
        CHECK(part.status == (i + 1 < frames.size() ? Status::More : Status::Ok));
        joined += part.body;
    }
    CHECK(joined == body);
}

}  // namespace

int main() {
    requestRoundTrip();
    badRequests();
    sizeLimit();
    responseRoundTrip();

    std::string lines, accents;
    for (int i = 0; i < 20000; ++i) lines += "row " + std::to_string(i) + "\n";
    for (int i = 0; i < 50000; ++i) accents += "\xC3\xA9";
    longBody(lines);
    longBody(accents);                      // one long line of 2-byte characters
    longBody(std::string(200000, '\x80'));  // not valid UTF-8: must still finish
    return finish();
}
