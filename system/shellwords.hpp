#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Splits text into words by sh's quoting and escaping rules, with no expansion. Empty when a quote or an escape is left unfinished.
// UTF-8 passes through intact: the quotes, escapes and separators are ASCII.
[[nodiscard]] std::optional<std::vector<std::string>> splitShellWords(std::string_view text);
