#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <future>
#include <numeric>
#include <thread>

#include "utils/mock_file_io.hpp"
#include "utils/mock_not_found_handler.hpp"
#include "utils/mock_request_handler.hpp"
#include "utils/test_client.hpp"

#include "beauty/server.hpp"
#include "beauty/i_socket.hpp"
#include "beauty/request_handler.hpp"

using namespace std::literals::chrono_literals;
using namespace beauty;

namespace {
enum class ExpectedResult { Connected, StatusLine, Headers, Content };
std::future<TestClient::TestResult> createFutureResult(
    TestClient& client,
    ExpectedResult expected = ExpectedResult::Content,
    size_t expectedContentLength = 0) {
    auto fut = std::async(std::launch::async, [&client, expected, expectedContentLength]() {
        switch (expected) {
            case ExpectedResult::Connected:
                return client.getConnectedResult(/*expectedContentLength*/);
            case ExpectedResult::StatusLine:
                return client.getStatusLineResult();
            case ExpectedResult::Headers:
                return client.getHeaderResult();
            case ExpectedResult::Content:
            default:
                return client.getContentResult(expectedContentLength);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return fut;
}

TestClient::TestResult openConnection(TestClient& c, const std::string& host, uint16_t port) {
    auto fut = createFutureResult(c, ExpectedResult::Connected);
    c.connect(host, std::to_string(port));
    return fut.get();
}

std::vector<char> convertToCharVec(const std::vector<uint32_t> v) {
    std::vector<char> ret(v.size() * sizeof(decltype(v)::value_type));
    std::memcpy(ret.data(), v.data(), v.size() * sizeof(decltype(v)::value_type));
    return ret;
}
std::vector<char> convertToCharVec(const std::string& s) {
    std::vector<char> ret(s.begin(), s.end());
    return ret;
}

// Test requests.
// We specify the "Connection: close" header so that the server will close the
// socket after transmitting the response. This will allow us to treat all data
// up until the EOF as the content.
const std::string GetIndexRequest =
    "GET /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\nConnection: close\r\n\r\n";

const std::string HeadIndexRequest =
    "HEAD /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\nConnection: close\r\n\r\n";

const std::string GetUriWithQueryRequest =
    "GET /file.bin?myKey=myVal HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\nConnection: "
    "keep-alive\r\n\r\n";

const std::string GetApiRequest =
    "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\nConnection: close\r\n\r\n";

}  // namespace

TEST_CASE("server should return binded port", "[server]") {
    asio::io_context ioc;
    Settings settings(0s, 0, 0);
    Server s(ioc, "127.0.0.1", "0", settings);
    uint16_t port = s.getBindedPort();
    REQUIRE(port != 0);
}

TEST_CASE("construction", "[server]") {
    SECTION("it should allow connection with simple constructor") {
        asio::io_context ioc;
        Settings settings(0s, 0, 0);
        Server s(ioc, 0, settings);
        uint16_t port = s.getBindedPort();
        REQUIRE(port != 0);

        auto t = std::thread(&asio::io_context::run, &ioc);
        TestClient c(ioc);
        auto res = openConnection(c, "127.0.0.1", port);
        REQUIRE(res.action_ == TestClient::TestResult::Opened);

        ioc.stop();
        t.join();
    }
    SECTION("it should allow connection with advanced constructor", "[server]") {
        asio::io_context ioc;
        Settings settings(0s, 0, 0);
        Server s(ioc, 0, settings);
        uint16_t port = s.getBindedPort();
        REQUIRE(port != 0);

        auto t = std::thread(&asio::io_context::run, &ioc);
        TestClient c(ioc);
        auto res = openConnection(c, "127.0.0.1", port);
        REQUIRE(res.action_ == TestClient::TestResult::Opened);

        ioc.stop();
        t.join();
    }
}

TEST_CASE("server without handlers", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    Settings settings(0s, 0, 0);
    Server s(ioc, 0, settings);
    uint16_t port = s.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should return 400 for malformad request") {
        // relative path not allowed
        const std::string malformadRequest =
            "GET ../index.html HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Accept: */*\r\n"
            "\r\n";
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(malformadRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 400);
    }
    SECTION("it should return 501 - not implemented for all valid requests") {
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 501);
    }
    SECTION("it should return version HTTP/1.1") {
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.httpVersion_ == "HTTP/1.1");
    }
    ioc.stop();
    t.join();
}

TEST_CASE("server with file handler", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    MockFileIO mockFileIO;
    Settings settings(0s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    dut.setFileIO(&mockFileIO);
    uint16_t port = dut.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should return 404") {
        mockFileIO.setMockFailToOpenReadFile();
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 404);
    }

    SECTION("it should call fileIO openFileForRead but not close when no file exists") {
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        mockFileIO.setMockFailToOpenReadFile();
        c.sendRequest(GetIndexRequest);

        fut.get();
        REQUIRE(mockFileIO.getOpenFileForReadCalls() == 1);
        REQUIRE(mockFileIO.getCloseReadFileCalls() == 0);
    }

    SECTION("it should call fileIO openFileForRead and close when file exists") {
        openConnection(c, "127.0.0.1", port);
        mockFileIO.createMockFile(100);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        fut.get();
        REQUIRE(mockFileIO.getOpenFileForReadCalls() == 1);
        REQUIRE(mockFileIO.getCloseReadFileCalls() == 1);
    }

    SECTION("it should assume index.html for directories") {
        openConnection(c, "127.0.0.1", port);

        mockFileIO.createMockFile(100);
        const std::string getDirectoryRequest =
            "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\nConnection: close\r\n\r\n";
        auto fut = createFutureResult(c);
        c.sendRequest(getDirectoryRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 100");
        REQUIRE(res.headers_[1] == "Content-Type: text/html");
        REQUIRE(res.headers_[2] == "Connection: close");
    }

    SECTION("it should return correct headers when no headers set in file handler") {
        openConnection(c, "127.0.0.1", port);
        mockFileIO.createMockFile(100);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();  // headers
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 100");
        REQUIRE(res.headers_[1] == "Content-Type: text/html");
        REQUIRE(res.headers_[2] == "Connection: close");
    }

    SECTION("it should return correct headers when headers set in file handler") {
        openConnection(c, "127.0.0.1", port);
        mockFileIO.createMockFile(100);
        mockFileIO.addHeader({"X-Custom-Header", "MyValue"});
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();  // headers
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.headers_.size() == 4);
        REQUIRE(res.headers_[0] == "X-Custom-Header: MyValue");
        REQUIRE(res.headers_[1] == "Content-Length: 100");
        REQUIRE(res.headers_[2] == "Content-Type: text/html");
        REQUIRE(res.headers_[3] == "Connection: close");
    }

    SECTION("it should return content less than chunk size") {
        openConnection(c, "127.0.0.1", port);

        const size_t fileSizeBytes = 100;
        mockFileIO.createMockFile(fileSizeBytes);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        std::vector<uint32_t> expectedContent(fileSizeBytes / sizeof(uint32_t));
        std::iota(expectedContent.begin(), expectedContent.end(), 0);
        REQUIRE(res.content_ == convertToCharVec(expectedContent));
    }

    SECTION("it should return content larger than chunk size") {
        openConnection(c, "127.0.0.1", port);

        const size_t fileSizeBytes = 10000;
        mockFileIO.createMockFile(fileSizeBytes);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        std::vector<uint32_t> expectedContent(fileSizeBytes / sizeof(uint32_t));
        std::iota(expectedContent.begin(), expectedContent.end(), 0);
        REQUIRE(res.content_ == convertToCharVec(expectedContent));
    }
    SECTION("it should return correct header for HEAD request") {
        openConnection(c, "127.0.0.1", port);

        mockFileIO.createMockFile(100);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(HeadIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadHeaders);
        REQUIRE(res.statusCode_ == 200);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 100");
        REQUIRE(res.headers_[1] == "Content-Type: text/html");
        REQUIRE(res.headers_[2] == "Connection: close");
    }

    ioc.stop();
    t.join();
}

TEST_CASE("server with request handler", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    std::vector<char> buffer;
    MockRequestHandler mockRequestHandler(buffer);
    Settings settings(0s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    uint16_t port = dut.getBindedPort();
    dut.addRequestHandler(std::bind(&MockRequestHandler::handleRequest,
                                    &mockRequestHandler,
                                    std::placeholders::_1,
                                    std::placeholders::_2));
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should call request handler when defined") {
        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(mockRequestHandler.getNoCalls() == 1);
    }
    SECTION("it should provide correct Request object") {
        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(GetUriWithQueryRequest);

        auto res = fut.get();
        Request req = mockRequestHandler.getReceivedRequest();
        REQUIRE(req.method_ == "GET");
        REQUIRE(req.uri_ == "/file.bin?myKey=myVal");
        REQUIRE(req.httpVersionMajor_ == 1);
        REQUIRE(req.httpVersionMinor_ == 1);
        REQUIRE(req.headers_.size() == 3);
        REQUIRE(req.headers_[0].name_ == "Host");
        REQUIRE(req.headers_[0].value_ == "127.0.0.1");
        REQUIRE(req.headers_[1].name_ == "Accept");
        REQUIRE(req.headers_[1].value_ == "*/*");
        REQUIRE(req.headers_[2].name_ == "Connection");
        REQUIRE(req.headers_[2].value_ == "keep-alive");
        REQUIRE(req.body_.size() == 0);
    }
    SECTION("it should respond with status code") {
        mockRequestHandler.setReturnToClient(true);
        mockRequestHandler.setMockedReply(Reply::status_type::unauthorized, "some content");
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 401);
    }
    SECTION("it should respond with headers") {
        mockRequestHandler.setMockedReply(Reply::status_type::ok, "some content");
        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);
        std::future<TestClient::TestResult> fut = createFutureResult(c);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 200);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 12");
        REQUIRE(res.headers_[1] == "Content-Type: text/plain");
        REQUIRE(res.headers_[2] == "Connection: close");
    }
    SECTION("it should respond with content") {
        std::string content = "this is some content";

        mockRequestHandler.setMockedReply(Reply::status_type::ok, content);
        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);
        std::future<TestClient::TestResult> fut = createFutureResult(c);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.content_ == convertToCharVec(content));
    }
    SECTION("it should call all handlers if they return true") {
        std::vector<char> buffer2;  // not used in test
        MockRequestHandler mockRequestHandler2(buffer2);
        dut.addRequestHandler(std::bind(&MockRequestHandler::handleRequest,
                                        &mockRequestHandler2,
                                        std::placeholders::_1,
                                        std::placeholders::_2));
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(mockRequestHandler.getNoCalls() == 1);
        REQUIRE(mockRequestHandler2.getNoCalls() == 1);
    }
    SECTION("it should only call all handlers until one returns false") {
        mockRequestHandler.setReturnToClient(true);
        std::vector<char> buffer2;  // not used in test
        MockRequestHandler mockRequestHandler2(buffer2);
        dut.addRequestHandler(std::bind(&MockRequestHandler::handleRequest,
                                        &mockRequestHandler2,
                                        std::placeholders::_1,
                                        std::placeholders::_2));
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(GetApiRequest);

        auto res = fut.get();
        REQUIRE(mockRequestHandler.getNoCalls() == 1);
        REQUIRE(mockRequestHandler2.getNoCalls() == 0);
    }
    SECTION("it should get the whole body when it comes in more than one read") {
        mockRequestHandler.setReturnToClient(true);
        mockRequestHandler.setMockedReply(Reply::status_type::ok, "ok");
        const std::string body = "{\"frequencyOffset\": 0}";
        const std::string headers =
            "PUT /api/settings HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Type: application/json\r\n"
            "Connection: close\r\n"
            "Content-Length: " +
            std::to_string(body.size()) + "\r\n\r\n";
        // headers alone, then the body; and a split inside the body
        for (const size_t split : {size_t{0}, size_t{5}}) {
            CAPTURE(split);
            TestClient client(ioc);
            openConnection(client, "127.0.0.1", port);
            const int callsBefore = mockRequestHandler.getNoCalls();
            auto fut = createFutureResult(client, ExpectedResult::Content, 2);
            client.sendRequest(headers + body.substr(0, split));
            std::this_thread::sleep_for(50ms);
            client.sendMore(body.substr(split));

            auto res = fut.get();
            CHECK(res.statusCode_ == 200);
            CHECK(mockRequestHandler.getNoCalls() == callsBefore + 1);
            Request req = mockRequestHandler.getReceivedRequest();
            CHECK(req.body_ == convertToCharVec(body));
        }
    }
    SECTION("it should complete a request whose first read ends inside the headers") {
        mockRequestHandler.setReturnToClient(true);
        mockRequestHandler.setMockedReply(Reply::status_type::ok, "ok");
        // Content-Length is parsed before a header that a full first read
        // (1024 bytes, the receive buffer) cuts.
        std::string start =
            "PUT /api/settings HTTP/1.1\r\n"
            "Content-Length: 1\r\n"
            "X-Filler: ";
        start += std::string(1024 - start.size(), 'a');
        REQUIRE(start.size() == 1024);
        const std::string rest = "aaaa\r\nConnection: close\r\n\r\nx";

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content, 2);
        c.sendRequest(start);
        std::this_thread::sleep_for(50ms);
        c.sendMore(rest);

        auto res = fut.get();
        CHECK(res.statusCode_ == 200);
        CHECK(mockRequestHandler.getNoCalls() == 1);
        CHECK(mockRequestHandler.getReceivedRequest().body_ == convertToCharVec("x"));
    }
    SECTION("it should return 413 when content exceeds max size") {
        mockRequestHandler.setReturnToClient(true);
        const std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 1025\r\n\r\n";
        const std::string requestBody = "{ \"data\": \"" + std::string(1009, 'x') + "\" }\r\n";
        REQUIRE(requestBody.length() == 1025);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        c.sendRequest(requestHeaders + requestBody);

        auto res = fut.get();
        REQUIRE(mockRequestHandler.getNoCalls() == 0);
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 413);
    }

    ioc.stop();
    t.join();
}

TEST_CASE("server with write fileIO", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    MockFileIO mockFileIO;
    Settings settings(0s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    dut.setFileIO(&mockFileIO);
    uint16_t port = dut.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should handle a complete multipart request") {
        // Note: It seems that clients typically post upto the end of each
        // multi-part header section, then make a new request for the file data
        // (First part). However this tests also checks that a complete post is
        // handled.
        const std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; "
            "boundary=--------------------------338874100326900647006157\r\n"
            "Content-Length: 221\r\n\r\n";
        const std::string requestBody =
            "--------------------------338874100326900647006157\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"firstpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "First part\n\r\n"
            "----------------------------338874100326900647006157--\r\n";
        REQUIRE(requestBody.length() == 221);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockFileIO::writeFile returns 201
        REQUIRE(res.content_.size() == 0);
        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 1);
        REQUIRE(mockFileIO.getLastData("/firstpart.txt0") == true);
        std::vector<char> result = mockFileIO.getMockWriteFile("/firstpart.txt0");
        std::vector<char> expected = {'F', 'i', 'r', 's', 't', ' ', 'p', 'a', 'r', 't', '\n'};
        REQUIRE(result == expected);
    }
    SECTION("it should respond with fileIOs bad response") {
        const std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; "
            "boundary=--------------------------338874100326900647006157\r\n"
            "Content-Length: 221\r\n\r\n";
        const std::string requestBody =
            "--------------------------338874100326900647006157\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"firstpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "First part\n\r\n"
            "----------------------------338874100326900647006157--\r\n";
        REQUIRE(requestBody.length() == 221);

        mockFileIO.setMockFailToOpenWriteFile();

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.statusCode_ == 500);  // MockFileIO::openFileForWrite
        std::string expectedContent =
            "MockFileIO test error: simulated failure to open file for write";
        REQUIRE(res.content_ == convertToCharVec(expectedContent));
    }
    SECTION("it should handle multiple parts in a multipart request") {
        const std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; "
            "boundary=--------------------------383973011316738131928582\r\n"
            "Content-Length: 394\r\n\r\n";

        const std::string requestBody =
            "----------------------------383973011316738131928582\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"firstpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "First part.\n\r\n"
            "----------------------------383973011316738131928582\r\n"
            "Content-Disposition: form-data; name=\"file2\"; filename=\"secondpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "Second part,\n\r\n----------------------------383973011316738131928582--\r\n";
        REQUIRE(requestBody.length() == 394);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockFileIO::openFileForWrite returns 201
        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 2);
        REQUIRE(mockFileIO.getLastData("/firstpart.txt0") == true);
        REQUIRE(mockFileIO.getLastData("/secondpart.txt0") == true);
        std::vector<char> result = mockFileIO.getMockWriteFile("/firstpart.txt0");
        std::vector<char> expected = {'F', 'i', 'r', 's', 't', ' ', 'p', 'a', 'r', 't', '.', '\n'};
        REQUIRE(result == expected);
        result = mockFileIO.getMockWriteFile("/secondpart.txt0");
        expected = {'S', 'e', 'c', 'o', 'n', 'd', ' ', 'p', 'a', 'r', 't', ',', '\n'};
        REQUIRE(result == expected);
    }

    SECTION("it should reject a multipart upload whose filename escapes the directory") {
        const std::string boundary = "boundary123456789";

        std::string requestBody =
            "--" + boundary +
            "\r\n"
            "Content-Disposition: form-data; name=\"file\"; "
            "filename=\"../../../tmp/evil.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "malicious\r\n" +
            "--" + boundary + "--\r\n";

        std::string requestHeaders =
            "POST /upload HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; boundary=" +
            boundary +
            "\r\n"
            "Content-Length: " +
            std::to_string(requestBody.length()) + "\r\n\r\n";

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        // The traversal filename must be refused and no file opened for writing.
        REQUIRE(res.statusCode_ == 400);
        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 0);
    }

    SECTION("it should reject a multipart upload with a rooted filename") {
        // "//tmp/evil.txt" joined with the request path is still rooted after a
        // backend strips one leading slash, escaping the document root.
        for (const std::string filename :
             {"//tmp/evil.txt", "/tmp/evil.txt", "\\\\tmp\\evil.txt"}) {
            const std::string boundary = "boundary123456789";

            std::string requestBody = "--" + boundary +
                                      "\r\n"
                                      "Content-Disposition: form-data; name=\"file\"; "
                                      "filename=\"" +
                                      filename +
                                      "\"\r\n"
                                      "Content-Type: text/plain\r\n\r\n"
                                      "malicious\r\n" +
                                      "--" + boundary + "--\r\n";

            std::string requestHeaders =
                "POST / HTTP/1.1\r\n"
                "Host: 127.0.0.1:8081\r\n"
                "Connection: close\r\n"
                "Content-Type: multipart/form-data; boundary=" +
                boundary +
                "\r\n"
                "Content-Length: " +
                std::to_string(requestBody.length()) + "\r\n\r\n";

            TestClient client(ioc);
            openConnection(client, "127.0.0.1", port);
            auto fut = createFutureResult(client, ExpectedResult::Content);
            client.sendRequest(requestHeaders + requestBody);
            auto res = fut.get();

            INFO("filename: " << filename);
            REQUIRE(res.statusCode_ == 400);
            REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 0);
        }
    }

    SECTION("it should abort an open upload when a later part has an unsafe filename") {
        // The first file spans several receive buffers, so it is open and
        // partially written when the unsafe second part is seen. The backend
        // only closes a write on its last data, so it must be told to abort.
        const std::string boundary = "boundary123456789";
        std::string largeFileContent(3000, 'A');

        std::string requestBody =
            "--" + boundary +
            "\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"safe.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n" +
            largeFileContent + "\r\n" + "--" + boundary +
            "\r\n"
            "Content-Disposition: form-data; name=\"file2\"; filename=\"../evil.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "malicious\r\n" +
            "--" + boundary + "--\r\n";

        std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Connection: close\r\n"
            "Content-Type: multipart/form-data; boundary=" +
            boundary +
            "\r\n"
            "Content-Length: " +
            std::to_string(requestBody.length()) + "\r\n\r\n";

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 400);
        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 1);
        REQUIRE(mockFileIO.getAbortWriteFileCalls() == 1);
        REQUIRE_FALSE(mockFileIO.isWriteFileOpen("/safe.txt0"));
    }

    SECTION("it should handle large multipart request that exceeds buffer size") {
        // Create a multipart request with total size > 1024 bytes to test doReadBody chunked
        // reading
        const std::string boundary = "boundary123456789";  // Boundary without leading --

        // Create file content that makes total request > 1024 bytes
        std::string largeFileContent(1024, 'A');  // 1024 A's

        std::string requestBody =
            "--" + boundary +
            "\r\n"
            "Content-Disposition: form-data; name=\"largefile\"; filename=\"largefile.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n" +
            largeFileContent + "\r\n" + "--" + boundary + "--\r\n";

        std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; boundary=" +
            boundary +
            "\r\n"
            "Content-Length: " +
            std::to_string(requestBody.length()) + "\r\n\r\n";

        // Verify total request size > 1024 to trigger chunked reading
        REQUIRE((requestHeaders + requestBody).length() > 1024);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockFileIO::openFileForWrite returns 201
        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 1);
        REQUIRE(mockFileIO.getLastData("/largefile.txt0") == true);
        std::vector<char> result = mockFileIO.getMockWriteFile("/largefile.txt0");
        std::vector<char> expected(largeFileContent.begin(), largeFileContent.end());
        CHECK(result.size() == expected.size());
        REQUIRE(result == expected);
    }

    ioc.stop();
    t.join();
}

TEST_CASE("request handler with 100-continue support", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    std::vector<char> buffer;
    MockRequestHandler mockRequestHandler(buffer);
    Settings settings(5s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    uint16_t port = dut.getBindedPort();

    dut.addRequestHandler(std::bind(&MockRequestHandler::handleRequest,
                                    &mockRequestHandler,
                                    std::placeholders::_1,
                                    std::placeholders::_2));
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should call expect continue handler when set") {
        bool handlerCalled = false;
        std::string capturedMethod;

        dut.setExpectContinueHandler([&](const Request& req, Reply& rep) -> void {
            handlerCalled = true;
            capturedMethod = req.method_;
            rep.send(Reply::status_type::ok);  // Approve the request
        });

        const std::string request100Continue =
            "PUT /data HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Length: 8\r\n"
            "Content-Type: text/plain\r\n"
            "Expect: 100-continue\r\n"
            "Connection: close\r\n\r\n";

        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);
        std::future<TestClient::TestResult> fut = createFutureResult(c, ExpectedResult::StatusLine);
        c.sendRequest(request100Continue);

        auto res = fut.get();
        REQUIRE(handlerCalled == true);
        REQUIRE(capturedMethod == "PUT");
        REQUIRE(res.statusCode_ == 100);
        REQUIRE(res.headers_.size() == 0);
    }

    SECTION("it should return rejected request from expect continue handler") {
        dut.setExpectContinueHandler([](const Request& /*req*/, Reply& rep) -> void {
            rep.addHeader("WWW-Authenticate", "Basic realm=\"Access to the site\"");
            rep.send(Reply::status_type::unauthorized);
        });

        const std::string request100Continue =
            "POST /upload HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Length: 12\r\n"
            "Content-Type: application/json\r\n"
            "Expect: 100-continue\r\n\r\n";

        openConnection(c, "127.0.0.1", port);

        std::future<TestClient::TestResult> fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(request100Continue);

        auto res = fut.get();
        // Should get 401 Unauthorized when rejected
        REQUIRE(res.statusCode_ == 401);
        REQUIRE(res.action_ == TestClient::TestResult::ReadHeaders);
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "WWW-Authenticate: Basic realm=\"Access to the site\"");
    }
    SECTION("it should approve 100-continue when no handler is set") {
        // Default behavior should approve all 100-continue requests
        const std::string request100Continue =
            "POST /upload HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Length: 12\r\n"
            "Content-Type: application/json\r\n"
            "Expect: 100-continue\r\n\r\n";

        const std::string requestBody = "Hello World!";

        mockRequestHandler.setMockedReply(Reply::status_type::created, "");
        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);

        // Use the 100-continue method that handles the entire flow
        std::future<TestClient::TestResult> fut =
            std::async(std::launch::async, [&c]() { return c.getExpect100Result(); });

        c.sendRequestWithExpect100(request100Continue, requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockRequestHandler returns 201
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 0");  // Response body is empty
        REQUIRE(res.headers_[1] == "Connection: keep-alive");
        REQUIRE(res.headers_[2].find("Keep-Alive:") == 0);  // Keep-Alive header

        Request req = mockRequestHandler.getReceivedRequest();
        REQUIRE(req.method_ == "POST");
        REQUIRE(req.requestPath_ == "/upload");
        REQUIRE(req.body_.size() == 12);
        REQUIRE(std::string(req.body_.begin(), req.body_.end()) == "Hello World!");
    }
    SECTION("it should handle request without expect continue header normally") {
        bool handlerCalled = false;

        dut.setExpectContinueHandler([&](const Request& /*req*/, Reply& rep) -> void {
            handlerCalled = true;
            rep.send(Reply::status_type::ok);  // Approve the request
        });

        // Regular POST request without Expect: 100-continue
        const std::string regularRequest =
            "POST /upload HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Length: 12\r\n"
            "Content-Type: application/json\r\n"
            "Connection: close\r\n\r\n"
            "Hello World!";

        mockRequestHandler.setReturnToClient(true);
        openConnection(c, "127.0.0.1", port);

        auto fut = createFutureResult(c, ExpectedResult::Headers);
        c.sendRequest(regularRequest);
        auto res = fut.get();

        // Expect continue handler should not be called for regular requests
        REQUIRE(handlerCalled == false);
        REQUIRE(mockRequestHandler.getNoCalls() == 1);

        Request req = mockRequestHandler.getReceivedRequest();
        REQUIRE(req.expectsContinue() == false);
        REQUIRE(std::string(req.body_.begin(), req.body_.end()) == "Hello World!");
    }
    SECTION("it should return 413 when content exceeds max size for 100-continue") {
        mockRequestHandler.setReturnToClient(true);
        const std::string request100Continue =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: application/json\r\n"
            "Expect: 100-continue\r\n"
            "Content-Length: 1025\r\n\r\n";
        const std::string requestBody = "{ \"data\": \"" + std::string(1009, 'x') + "\" }\r\n";
        REQUIRE(requestBody.length() == 1025);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        c.sendRequestWithExpect100(request100Continue, requestBody);

        auto res = fut.get();
        REQUIRE(mockRequestHandler.getNoCalls() == 0);
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        REQUIRE(res.statusCode_ == 413);
    }

    ioc.stop();
    t.join();
}

TEST_CASE("server with write fileIO with 100-continue support", "[server]") {
    asio::io_context ioc;
    TestClient c(ioc);

    MockFileIO mockFileIO;
    Settings settings(5s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    dut.setFileIO(&mockFileIO);
    uint16_t port = dut.getBindedPort();

    // add a dummy that does nothing
    std::vector<char> buffer;
    MockRequestHandler mockRequestHandler(buffer);
    mockRequestHandler.setReturnToClient(false);
    dut.addRequestHandler(std::bind(&MockRequestHandler::handleRequest,
                                    &mockRequestHandler,
                                    std::placeholders::_1,
                                    std::placeholders::_2));

    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("it should handle a complete multipart request with expect 100-continue") {
        // Note: It seems that clients typically post upto the end of each
        // multi-part header section, then make a new request for the file data
        // (First part). However this tests also checks that a complete post is
        // handled.
        const std::string request100Continue =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; "
            "boundary=--------------------------338874100326900647006157\r\n"
            "Content-Length: 221\r\n"
            "Expect: 100-continue\r\n\r\n";
        const std::string requestBody =
            "--------------------------338874100326900647006157\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"firstpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "First part\n\r\n"
            "----------------------------338874100326900647006157--\r\n";

        openConnection(c, "127.0.0.1", port);
        std::future<TestClient::TestResult> fut =
            std::async(std::launch::async, [&c]() { return c.getExpect100Result(); });
        c.sendMultiPartRequestWithExpect100(request100Continue, {requestBody});
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockFileIO::writeFile returns 201
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 0");
        REQUIRE(res.headers_[1] == "Connection: keep-alive");
        REQUIRE(res.headers_[2].find("Keep-Alive:") == 0);

        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 1);
        REQUIRE(mockFileIO.getLastData("/firstpart.txt0") == true);
        std::vector<char> result = mockFileIO.getMockWriteFile("/firstpart.txt0");
        std::vector<char> expected = {'F', 'i', 'r', 's', 't', ' ', 'p', 'a', 'r', 't', '\n'};
        REQUIRE(result == expected);
    }

    SECTION("it should handle large multipart request with expect 100-continue") {
        // Create a multipart request with total size > 1024 bytes to test
        // doReadBodyAfter100Continue chunked reading
        const std::string boundary = "boundary987654321";  // Boundary without leading --

        // Create file content that makes total request > 1024 bytes
        std::string largeFileContent(800, 'B');  // 800 B's

        std::string requestBody =
            "--" + boundary +
            "\r\n"
            "Content-Disposition: form-data; name=\"largefile\"; filename=\"largefile100.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n" +
            largeFileContent + "\r\n" + "--" + boundary + "--\r\n";

        std::string request100Continue =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Content-Type: multipart/form-data; boundary=" +
            boundary +
            "\r\n"
            "Content-Length: " +
            std::to_string(requestBody.length()) +
            "\r\n"
            "Expect: 100-continue\r\n\r\n";

        // Verify total request size > 1024 to trigger chunked reading
        REQUIRE((request100Continue + requestBody).length() > 1024);

        openConnection(c, "127.0.0.1", port);
        std::future<TestClient::TestResult> fut =
            std::async(std::launch::async, [&c]() { return c.getExpect100Result(); });
        c.sendRequestWithExpect100(request100Continue, requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 201);  // MockFileIO::writeFile returns 201
        REQUIRE(res.headers_.size() == 3);
        REQUIRE(res.headers_[0] == "Content-Length: 0");
        REQUIRE(res.headers_[1] == "Connection: keep-alive");
        REQUIRE(res.headers_[2].find("Keep-Alive:") == 0);

        REQUIRE(mockFileIO.getOpenFileForWriteCalls() == 1);
        REQUIRE(mockFileIO.getLastData("/largefile100.txt0") == true);
        std::vector<char> result = mockFileIO.getMockWriteFile("/largefile100.txt0");
        std::vector<char> expected(largeFileContent.begin(), largeFileContent.end());
        REQUIRE(result == expected);
    }
    SECTION("it should return 417 expected fail when client send body with 100-continue") {
        const std::string requestHeaders =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:8081\r\n"
            "Accept-Encoding: gzip, deflate, br\r\n"
            "Connection: keep-alive\r\n"
            "Expect: 100-continue\r\n"
            "Content-Type: multipart/form-data; "
            "boundary=--------------------------338874100326900647006157\r\n"
            "Content-Length: 221\r\n\r\n";
        const std::string requestBody =
            "--------------------------338874100326900647006157\r\n"
            "Content-Disposition: form-data; name=\"file1\"; filename=\"firstpart.txt\"\r\n"
            "Content-Type: text/plain\r\n\r\n"
            "First part\n\r\n"
            "----------------------------338874100326900647006157--\r\n";
        REQUIRE(requestBody.length() == 221);

        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c, ExpectedResult::Content);
        // send a normal request with body instead of using 100-continue method
        c.sendRequest(requestHeaders + requestBody);
        auto res = fut.get();

        REQUIRE(res.statusCode_ == 417);  // Expectation Failed
    }

    ioc.stop();
    t.join();
}

// --- ISocket / PlainSocket tests ---
// Verify that the ISocket abstraction layer works correctly with PlainSocket,
// ensuring the refactoring for SSL support does not break plain HTTP.

TEST_CASE("PlainSocket implements ISocket interface", "[server][isocket]") {
    asio::io_context ioc;

    SECTION("it should report not open when freshly constructed") {
        PlainSocket sock(ioc);
        REQUIRE(sock.isOpen() == false);
    }

    SECTION("it should expose the underlying tcp socket") {
        PlainSocket sock(ioc);
        asio::ip::tcp::socket& ref = sock.tcpSocket();
        REQUIRE(ref.is_open() == false);
    }

    SECTION("it should close without error when not open") {
        PlainSocket sock(ioc);
        sock.close();  // Should not throw
    }

    SECTION("asyncHandshake should complete synchronously with success") {
        PlainSocket sock(ioc);
        bool called = false;
        std::error_code result;
        sock.asyncHandshake(true, [&](const std::error_code& ec) {
            called = true;
            result = ec;
        });
        // PlainSocket::asyncHandshake calls the handler synchronously
        REQUIRE(called == true);
        REQUIRE(!result);
    }

    SECTION("needsHandshake should return false") {
        PlainSocket sock(ioc);
        REQUIRE(sock.needsHandshake() == false);
    }
}

TEST_CASE("server with PlainSocket serves HTTP through ISocket", "[server][isocket]") {
    // This test verifies that the Connection→ISocket refactoring does not
    // break the plain HTTP path.  It exercises the full accept→handshake→
    // read→write→close cycle through PlainSocket.
    asio::io_context ioc;
    TestClient c(ioc);

    Settings settings(0s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    uint16_t port = dut.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("GET request works through ISocket PlainSocket path") {
        openConnection(c, "127.0.0.1", port);
        auto fut = createFutureResult(c);
        c.sendRequest(GetIndexRequest);

        auto res = fut.get();
        REQUIRE(res.action_ == TestClient::TestResult::ReadContent);
        // Without handlers, server returns 501 Not Implemented
        REQUIRE(res.statusCode_ == 501);
    }

    ioc.stop();
    t.join();
}

#ifdef BEAUTY_ENABLE_SSL
#include <asio/ssl.hpp>
#include "beauty/ssl_socket.hpp"

// Self-signed test certificate and key (localhost, valid 2026–2036).
// Generated with: openssl req -x509 -newkey rsa:2048 -keyout key.pem -out cert.pem -days 3650
// -nodes -subj '/CN=localhost' These are test-only and contain no secret value.
static const char TEST_CERT[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDCTCCAfGgAwIBAgIUHjkzHDahw+S7eqVS2BFtR09IRUAwDQYJKoZIhvcNAQEL\n"
    "BQAwFDESMBAGA1UEAwwJbG9jYWxob3N0MB4XDTI2MDcwNzEzNDQ1M1oXDTM2MDcw\n"
    "NDEzNDQ1M1owFDESMBAGA1UEAwwJbG9jYWxob3N0MIIBIjANBgkqhkiG9w0BAQEF\n"
    "AAOCAQ8AMIIBCgKCAQEAxSyeOmNSfsGCwv5xr4Eb6GI6vGeNlU0TcJjpBeh1H8/i\n"
    "AKgjJKdGqWL3nOQWx21uZM7djQKb7UpsmNmFHTXilN4OUrbsoJvEEFvLb0sX0IYA\n"
    "KECZZvMkiA7MwDo8TOw+/PpVspUnnkpB3PaMeX/rfUCwR/DU1JZzCi/acLcZy8oJ\n"
    "GhLvoqmZ6BfJbTDFvw6PBwmSkGqLBu7ZQRgEeJ4pCoNkj03DAGTEkjrOUPK2ywzq\n"
    "2g3Z+ImbmfgdmwVQFsQIgBCHKpcf3jSSaUKv5YWiZFnOep0z7W7MuI7Kynp7o/G+\n"
    "IuBWpqhUBRNhTAM4/Vhkl/5Qo3lXOgmOaT3/0tsacwIDAQABo1MwUTAdBgNVHQ4E\n"
    "FgQU0rop38elBlEjWcykuyTQ3rHSt68wHwYDVR0jBBgwFoAU0rop38elBlEjWcyk\n"
    "uyTQ3rHSt68wDwYDVR0TAQH/BAUwAwEB/zANBgkqhkiG9w0BAQsFAAOCAQEARQ01\n"
    "47UGwF9keWuNLMN+ge5B+LHu7I8pSKDDeILlqQwQ8Mvv5v4ZHch7KxZXr2adgHOF\n"
    "LthcakXJiFHYnLb2V/1e2gOeyZnYYKBDi2xoq7mT03jZF8ZMZIHOdK4pEzOv1H/K\n"
    "uGH9qQvijjBznhAZQXwQXuUohxu8fMx40XMUN/t+VWxqVGjjfIZmfjYaPpg8j9TO\n"
    "X//yB5g+/Rolmt8F4/x6pfr8UZWUH4ubz+fxh939474SlTtWCGtQVGhxhPfl32R9\n"
    "iAhP0OpDnkSTJByCjcilKhmwpkxf5ThG8v6qEgcrLOKpTFzhYOHTyuLntRKKcYgo\n"
    "YbgHN0DAKn5U88Ybhw==\n"
    "-----END CERTIFICATE-----\n";

static const char TEST_KEY[] =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQDFLJ46Y1J+wYLC\n"
    "/nGvgRvoYjq8Z42VTRNwmOkF6HUfz+IAqCMkp0apYvec5BbHbW5kzt2NApvtSmyY\n"
    "2YUdNeKU3g5Stuygm8QQW8tvSxfQhgAoQJlm8ySIDszAOjxM7D78+lWylSeeSkHc\n"
    "9ox5f+t9QLBH8NTUlnMKL9pwtxnLygkaEu+iqZnoF8ltMMW/Do8HCZKQaosG7tlB\n"
    "GAR4nikKg2SPTcMAZMSSOs5Q8rbLDOraDdn4iZuZ+B2bBVAWxAiAEIcqlx/eNJJp\n"
    "Qq/lhaJkWc56nTPtbsy4jsrKenuj8b4i4FamqFQFE2FMAzj9WGSX/lCjeVc6CY5p\n"
    "Pf/S2xpzAgMBAAECggEAGRFPHIU8G7lmcnv+4B09+xFh/kn8Chs+eXY3SfT/zweS\n"
    "6Bp4PVS2+xoF+QBWlQwomNBkAmVuhYCMxfIBpnEPWXXRxFpVQyYKizngZ0nYwT4I\n"
    "DxYHartGzbVz+oxs1irC5068TnQAEXPHY9xEh73npoju4HaR2GU4QvdKgkIFGY9g\n"
    "nI+YmW4Mlij3bUR1mpEVDGtPZjxtIfUYt7fDsJAJ9P6NYpN41xT2AqnWg/FV5MLX\n"
    "4hG9woo80CVs1+LA7gUyG49Y6nX+D9A5d6QhWvWhipETmi0bwXimrUAtl8wYqY7k\n"
    "zfDPBw36tNM6R9Sb71oH1u6vAPgxLcs1ypcUFzt/QQKBgQD6BlYtRxwG2HSZUE5d\n"
    "bgCEqBeH+KEO21R5apBS5VOrRSjUFZbxxgXaTXj1afSjr43qPAoS69GiXe0xsWgP\n"
    "jAo4ONIibr/qDJGBdiWkI7pzq4auSXLDqPydXpcsQGdVn9tdtzQzfxTxbkC6Ys51\n"
    "WPHv5dhRgBSh3oAze/yj6yRWGQKBgQDJ4vCWU/mKkxel56we2kBRe9DdMggPdCsR\n"
    "ZysLppg1mNkzZ94KTEI+9T7sRAg4CSlSUUaEbe6vDYSP0geofcGNZc0QvNt+44KU\n"
    "0zu9f3WBjN59II1vsk5LMPQ2sJ0HHghqmHsxib3asuhPT/v95dhon0RqkC8uWkus\n"
    "G69FltvOawKBgAZmzyINpgwO0r1yLu95d43t99xFY2pL91e8gMF+mavS836qpti9\n"
    "5zx1q1ktQ1RFlG6g5ukhHJb5rK8PCckMHt7dpZO4HjXR6I/WBJS1TXrUs3gW7VdR\n"
    "JlapK1m4tGye0TEPFckTweeEmSesi/i5NEieK/G6Q8z5M3MeA5P221FRAoGAIenG\n"
    "YmpO0/Frmon1RuWAwm9bIZ0i732jMnQzLezZSr+XVORQz0gKJMtLu6KeAtO/Jj3S\n"
    "67IP00YhC4vLj4k4d0kvjm07LfCH4fot4eJEWfPQ+BH80FOShVz+2SUH68cmwMlG\n"
    "gIbT5qYBEjmsafUvSjve4UvBMTcn2Qx5f+YcnGsCgYEAwbDwGUDWqGyd2BuJ0PJm\n"
    "Gxcqw5EavqJQUZpJpPRrNfczJH09i9OyavOfOL/e63SiUnNhPEieQMsv/Gi3v+DI\n"
    "s5xQ81EqrQqL971z1GTPoTdIax6NY4OODOk8WBtg83XYihOfUMGyJRsMkLfDhA8I\n"
    "Wdh4yNc0TsVClf4VExc++1g=\n"
    "-----END PRIVATE KEY-----\n";

TEST_CASE("SslSocket properties", "[server][ssl]") {
    asio::io_context ioc;
    asio::ssl::context sslCtx(asio::ssl::context::tlsv12);

    SECTION("needsHandshake should return true") {
        SslSocket sock(ioc, sslCtx);
        REQUIRE(sock.needsHandshake() == true);
    }

    SECTION("it should report not open when freshly constructed") {
        SslSocket sock(ioc, sslCtx);
        REQUIRE(sock.isOpen() == false);
    }

    SECTION("it should close without error when not open") {
        SslSocket sock(ioc, sslCtx);
        sock.close();  // Should not throw
    }
}

TEST_CASE("SSL server accepts TLS connections", "[server][ssl]") {
    asio::io_context ioc;

    // Set up SSL context with test certificate
    asio::ssl::context sslCtx(asio::ssl::context::tlsv12);
    sslCtx.set_options(asio::ssl::context::default_workarounds | asio::ssl::context::no_sslv2);
    sslCtx.use_certificate_chain(asio::buffer(TEST_CERT, sizeof(TEST_CERT)));
    sslCtx.use_private_key(asio::buffer(TEST_KEY, sizeof(TEST_KEY)), asio::ssl::context::pem);

    Settings settings(0s, 0, 0);
    Server dut(ioc, "127.0.0.1", "0", sslCtx, settings);
    uint16_t port = dut.getBindedPort();
    REQUIRE(port != 0);

    auto t = std::thread(&asio::io_context::run, &ioc);

    SECTION("TLS handshake and HTTP request/response cycle") {
        // Use an SSL client socket to connect, handshake, and send a request
        asio::ssl::context clientCtx(asio::ssl::context::tlsv12_client);
        clientCtx.set_verify_mode(asio::ssl::verify_none);  // Self-signed cert

        asio::ip::tcp::resolver resolver(ioc);
        auto endpoints = resolver.resolve("127.0.0.1", std::to_string(port));

        asio::ssl::stream<asio::ip::tcp::socket> clientStream(ioc, clientCtx);
        asio::connect(clientStream.next_layer(), endpoints);
        clientStream.handshake(asio::ssl::stream_base::client);

        // Send a simple HTTP request over TLS
        std::string request = GetIndexRequest;
        asio::write(clientStream, asio::buffer(request));

        // Read the response
        asio::streambuf response;
        std::error_code ec;
        asio::read_until(clientStream, response, "\r\n", ec);

        std::istream responseStream(&response);
        std::string httpVersion;
        unsigned int statusCode;
        responseStream >> httpVersion >> statusCode;

        REQUIRE(httpVersion == "HTTP/1.1");
        // Without handlers, server returns 501
        REQUIRE(statusCode == 501);

        clientStream.shutdown(ec);  // Ignore shutdown errors
    }

    ioc.stop();
    t.join();
}
#endif  // BEAUTY_ENABLE_SSL

TEST_CASE("server enforces the concurrent connection limit", "[server]") {
    asio::io_context ioc;

    MockFileIO mockFileIO;
    mockFileIO.createMockFile(64);

    // keepAliveTimeout 5s so the first connection stays open; connectionLimit 1.
    // keepAliveThresholdPercent 0 disables soft shedding so the first connection
    // keeps its slot via keep-alive and the second one hits the hard cap.
    Settings settings(5s, 100, 1, 0);
    Server dut(ioc, "127.0.0.1", "0", settings);
    dut.setFileIO(&mockFileIO);
    uint16_t port = dut.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    TestClient a(ioc);
    TestClient b(ioc);

    // The first connection is accepted, served a 200, and kept open (keep-alive).
    openConnection(a, "127.0.0.1", port);
    {
        auto fut = createFutureResult(a, ExpectedResult::Headers);
        a.sendRequest(
            "GET /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n");
        auto res = fut.get();
        REQUIRE(res.statusCode_ == 200);
    }

    // The second connection exceeds the hard cap and is refused with 503.
    openConnection(b, "127.0.0.1", port);
    {
        auto fut = createFutureResult(b, ExpectedResult::StatusLine);
        b.sendRequest(
            "GET /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
        auto res = fut.get();
        REQUIRE(res.statusCode_ == 503);
    }

    ioc.stop();
    t.join();
}

TEST_CASE("server expires idle connections that are not offered keep-alive", "[server]") {
    asio::io_context ioc;

    MockFileIO mockFileIO;
    mockFileIO.createMockFile(64);

    // connectionLimit 1 with the default 75% soft threshold: the only slot is
    // served without keep-alive. A client that connects and never sends a
    // request must still be expired after keepAliveTimeout (1s), otherwise it
    // holds the only slot forever.
    Settings settings(1s, 100, 1);
    Server dut(ioc, "127.0.0.1", "0", settings);
    dut.setFileIO(&mockFileIO);
    uint16_t port = dut.getBindedPort();
    auto t = std::thread(&asio::io_context::run, &ioc);

    TestClient idle(ioc);
    TestClient b(ioc);

    openConnection(idle, "127.0.0.1", port);

    // keepAliveTimeout 1s + 1s tick granularity, with margin.
    std::this_thread::sleep_for(3500ms);

    openConnection(b, "127.0.0.1", port);
    {
        auto fut = createFutureResult(b, ExpectedResult::Content);
        b.sendRequest(
            "GET /index.html HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
        auto res = fut.get();
        REQUIRE(res.statusCode_ == 200);
    }

    ioc.stop();
    t.join();
}

// Deterministic unit test of the expiry decision ConnectionManager::tick()
// applies to plain HTTP connections.
TEST_CASE("httpConnectionExpired inactivity and request-count logic", "[connection_policy]") {
    const auto now = std::chrono::steady_clock::now();

    SECTION("an idle keep-alive connection expires after keepAliveTimeout") {
        Settings s(5s, 100);
        REQUIRE_FALSE(httpConnectionExpired(s, true, now - 4s, 0, now));
        REQUIRE(httpConnectionExpired(s, true, now - 6s, 0, now));
    }

    SECTION("an idle connection without keep-alive expires too") {
        // Connections shed by the soft threshold, or whose client asked for
        // Connection: close, must not be able to hold a slot indefinitely.
        Settings s(5s, 100, 1);
        REQUIRE_FALSE(httpConnectionExpired(s, false, now - 4s, 0, now));
        REQUIRE(httpConnectionExpired(s, false, now - 6s, 0, now));
    }

    SECTION("no inactivity expiry when keepAliveTimeout is 0") {
        Settings s(0s, 100);
        REQUIRE_FALSE(httpConnectionExpired(s, false, now - 1h, 0, now));
    }

    SECTION("the request-count limit only applies to keep-alive connections") {
        Settings s(5s, 3);
        REQUIRE_FALSE(httpConnectionExpired(s, true, now, 2, now));
        REQUIRE(httpConnectionExpired(s, true, now, 3, now));
        REQUIRE_FALSE(httpConnectionExpired(s, false, now, 3, now));
    }
}

// Deterministic unit test of the keep-alive decision used by ConnectionManager
// as connections approach the hard cap. Tagged outside [server] so it is not
// subject to the networked server harness.
TEST_CASE("keepAliveAllowed soft threshold logic", "[connection_policy]") {
    SECTION("keep-alive disabled when keepAliveTimeout is 0") {
        Settings s(0s, 100, 10, 50);
        REQUIRE_FALSE(keepAliveAllowed(s, 1));
        REQUIRE_FALSE(keepAliveAllowed(s, 100));
    }

    SECTION("always on when there is no hard cap") {
        Settings s(5s, 100, 0, 50);
        REQUIRE(keepAliveAllowed(s, 1));
        REQUIRE(keepAliveAllowed(s, 1000));
    }

    SECTION("always on up to the cap when threshold percent is 0") {
        Settings s(5s, 100, 4, 0);
        REQUIRE(keepAliveAllowed(s, 1));
        REQUIRE(keepAliveAllowed(s, 4));
    }

    SECTION("granted below the threshold, withheld at and above it") {
        // cap 10, threshold 50% => soft limit at 5 connections.
        Settings s(5s, 100, 10, 50);
        REQUIRE(keepAliveAllowed(s, 1));
        REQUIRE(keepAliveAllowed(s, 4));
        REQUIRE_FALSE(keepAliveAllowed(s, 5));
        REQUIRE_FALSE(keepAliveAllowed(s, 6));
    }

    SECTION("withheld on the first connection when the cap is tiny") {
        // cap 2, threshold 50% => soft limit is one connection.
        Settings s(5s, 100, 2, 50);
        REQUIRE_FALSE(keepAliveAllowed(s, 1));

        // cap 1, threshold 100% => the single allowed connection is at the cap.
        Settings s2(5s, 100, 1, 100);
        REQUIRE_FALSE(keepAliveAllowed(s2, 1));
    }
}
