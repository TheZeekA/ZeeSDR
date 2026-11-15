// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <json.hpp>
#include <zeesdr/api.h>

namespace zeesdr {

struct VisibleWhenContext {
    std::function<std::optional<nlohmann::json>(std::string_view ident)> lookup;
};

class ZEESDR_API VisibleWhen {
public:
    struct Node;  // AST node (defined in the .cpp)

    // Returns a VisibleWhen, or an error string of the form "col N: <message>".
    static std::variant<VisibleWhen, std::string> parse(std::string_view expr);

    bool evaluate(const VisibleWhenContext& ctx) const;       // unknown identifier -> false
    const std::vector<std::string>& identifiers() const { return idents_; }  // for lint

private:
    std::shared_ptr<const Node> root_;  // null == empty expression (always true)
    std::vector<std::string> idents_;
};

}  // namespace zeesdr
