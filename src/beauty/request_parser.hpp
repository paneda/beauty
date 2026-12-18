#pragma once

#include <vector>
#include <string>
#include <limits>

namespace beauty {

struct Request;

// Parser for incoming requests.
class RequestParser {
   public:
    RequestParser();
    ~RequestParser() = default;

    // Reset to initial parser state.
    void reset();

    // Result of parse.
    enum result_type {
        good_complete,
        good_part,
        good_headers_expect_continue,
        expect_continue_with_body,  // Protocol violation: Expect 100-continue with body data
        upgrade_to_websocket,
        bad,
        version_not_supported,
        missing_content_length,
        indeterminate
    };

    // Parse some data. The enum return value is good when a complete request
    // has been parsed, bad if the data is invalid, good_part when more
    // data is required.
    // from: where the new data starts in content. While a body is being
    // received (after good_part), content holds the body bytes received so
    // far in [0, from) and the new ones after them.
    result_type parse(Request &req, std::vector<char> &content, size_t from = 0);

   private:
    // Handle the next character of input.
    result_type consume(Request &req, std::vector<char> &content, char input);

    // Stores interesting header values on the request. Returns false when the
    // headers are invalid and the request must be rejected (e.g. a duplicate
    // Content-Length).
    bool storeHeaderValueIfNeeded(Request &req);
    result_type checkRequestAfterAllHeaders(Request &req);

    // The current state of the parser.
    enum state {
        method_start,
        method,
        uri_start,
        uri,
        http_version_h,
        http_version_t_1,
        http_version_t_2,
        http_version_p,
        http_version_slash,
        http_version_major_start,
        http_version_major,
        http_version_minor_start,
        http_version_minor,
        expecting_newline_1,
        header_line_start,
        header_lws,
        header_name,
        space_before_header_value,
        header_value,
        expecting_newline_2,
        expecting_newline_3,
        post,
    } state_;

    std::size_t contentLength_ = std::numeric_limits<size_t>::max();
};

}  // namespace beauty
