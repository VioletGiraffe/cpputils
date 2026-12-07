#include "shellwords.hpp"

#include <utility>

std::optional<std::vector<std::string>> splitShellWords(const std::string_view text)
{
	std::vector<std::string> words;
	std::string word;
	bool inWord = false; // Set by a quote too: '' is an empty word
	enum class Quote { None, Single, Double } quote = Quote::None;

	for (size_t i = 0; i < text.size(); ++i)
	{
		const char c = text[i];
		if (quote == Quote::Single)
		{
			if (c == '\'')
				quote = Quote::None;
			else
				word += c;
		}
		else if (c == '\\')
		{
			if (++i == text.size())
				return std::nullopt;

			const char escaped = text[i];
			if (escaped == '\n')
				continue; // Line continuation

			// Inside double quotes a backslash escapes only these, and is literal before anything else
			static constexpr std::string_view escapableInDoubleQuotes = "$`\"\\";
			if (quote == Quote::Double && escapableInDoubleQuotes.find(escaped) == std::string_view::npos)
				word += '\\';

			word += escaped;
			inWord = true;
		}
		else if (quote == Quote::Double)
		{
			if (c == '\"')
				quote = Quote::None;
			else
				word += c;
		}
		else if (c == '\'' || c == '\"')
		{
			quote = c == '\'' ? Quote::Single : Quote::Double;
			inWord = true;
		}
		else if (c == ' ' || c == '\t' || c == '\n')
		{
			if (inWord)
				words.push_back(std::exchange(word, {}));
			inWord = false;
		}
		else
		{
			word += c;
			inWord = true;
		}
	}

	if (quote != Quote::None)
		return std::nullopt;

	if (inWord)
		words.push_back(std::move(word));

	return words;
}
