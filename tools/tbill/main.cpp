// tbill: command-line client for a running tbilld.
//
//   tbill [--host=127.0.0.1] [--port=8420] [--key=API_KEY] <command> [args]
//
// Commands:
//   get <path>                     GET any API path, e.g. get /v1/customers
//   post <path> [json]             POST a JSON body (or read it from stdin with -)
//   delete <path>
//   advance <iso-time | +Nd>       move the billing clock
//   trial-balance [YYYY-MM-DD]
//   mrr
#include <cstdio>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "core/http.h"
#include "core/json.h"
#include "core/strings.h"

using namespace tbill;

static int usage() {
    std::fprintf(stderr,
                 "usage: tbill [--host=H] [--port=P] [--key=K] get|post|delete|advance|trial-balance|mrr ...\n");
    return 2;
}

int main(int argc, char** argv) {
    std::string host = "127.0.0.1", key;
    uint16_t port = 8420;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (core::startsWith(a, "--host=")) host = a.substr(7);
        else if (core::startsWith(a, "--port=")) port = static_cast<uint16_t>(core::parseInt(a.substr(7)).value_or(8420));
        else if (core::startsWith(a, "--key=")) key = a.substr(6);
        else args.push_back(a);
    }
    if (args.empty()) return usage();
    std::string method = "GET", path, body;
    const std::string& cmd = args[0];
    if (cmd == "get" && args.size() >= 2) {
        path = args[1];
    } else if (cmd == "delete" && args.size() >= 2) {
        method = "DELETE";
        path = args[1];
    } else if (cmd == "post" && args.size() >= 2) {
        method = "POST";
        path = args[1];
        if (args.size() >= 3 && args[2] == "-") body.assign(std::istreambuf_iterator<char>(std::cin), {});
        else if (args.size() >= 3) body = args[2];
    } else if (cmd == "advance" && args.size() >= 2) {
        method = "POST";
        path = "/v1/clock/advance";
        if (args[1].size() > 2 && args[1][0] == '+' && args[1].back() == 'd')
            body = core::Value::object({{"days", core::parseInt(args[1].substr(1, args[1].size() - 2)).value_or(0)}}).dump();
        else
            body = core::Value::object({{"to", args[1]}}).dump();
    } else if (cmd == "trial-balance") {
        path = "/v1/ledger/trial_balance" + (args.size() >= 2 ? "?as_of=" + args[1] : std::string());
    } else if (cmd == "mrr") {
        path = "/v1/reports/mrr";
    } else {
        return usage();
    }
    std::map<std::string, std::string> headers;
    if (!key.empty()) headers["Authorization"] = "Bearer " + key;
    core::ClientResponse resp = core::httpRequest(host, port, method, path, body, headers);
    if (!resp.error.empty()) {
        std::fprintf(stderr, "tbill: %s\n", resp.error.c_str());
        return 1;
    }
    try {
        std::printf("%s\n", core::Value::parse(resp.body).dump(2).c_str());
    } catch (const std::exception&) {
        std::printf("%s\n", resp.body.c_str());
    }
    return resp.ok() ? 0 : 1;
}
