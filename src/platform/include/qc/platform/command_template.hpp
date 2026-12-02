// Command templates ("kitty --directory {dir}") expanded to argv arrays. Paths never pass through a shell.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qc {

using Substitution = std::pair<std::string_view, std::string>;  // placeholder name (without braces) -> value

// Splits on whitespace honouring '...' and "..." quotes (backslash escapes inside double quotes), then replaces
// {name} inside each token. Substituted values stay inside their token, so spaces in paths are safe.
// Returns nullopt for an empty template or an unterminated quote.
std::optional<std::vector<std::string>> expand_command_template(std::string_view tmpl,
                                                                const std::vector<Substitution>& subs);

}  // namespace qc
