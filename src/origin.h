#pragma once
#include <string>

// Header-only, so the thin client library shares it with the engine.
// "https://User@Host:443\a?b" -> "https://host", "blob:https://h/x" -> "https://h", "app:x" -> "app:".
// Of the URL standard: user info and default ports are dropped, in web schemes "\" ends the host like "/".
namespace yurba::embed::detail
{
	inline std::string origin_of(std::string url)
	{
		const auto lower = [](std::string text)
		{
			for(char& c : text)
				if(c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');

			return text;
		};

		if(lower(url.substr(0, 5)) == "blob:") url.erase(0, 5);

		size_t colon = url.find(':');
		if(colon == std::string::npos) return std::string();

		std::string scheme = lower(url.substr(0, colon));
		if(url.compare(colon, 3, "://") != 0) return scheme + ":";

		bool special = scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss" || scheme == "file";

		size_t start = colon + 3;
		size_t end = url.find_first_of(special ? "/?#\\" : "/?#", start);

		std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);

		size_t at = host.rfind('@');
		if(at != std::string::npos) host = host.substr(at + 1);

		host = lower(host);

		size_t port = host.rfind(':');
		if(port != std::string::npos && host.find(']', port) == std::string::npos)
		{
			std::string number = host.substr(port + 1);
			bool secure = scheme == "https" || scheme == "wss";
			bool plain = scheme == "http" || scheme == "ws";

			if(number.empty() || (number == "443" && secure) || (number == "80" && plain)) host.erase(port);
		}

		return scheme + "://" + host;
	}
} // namespace yurba::embed::detail
