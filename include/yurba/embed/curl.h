#pragma once

// needs curl.lib and nghttp2.lib

#include <yurba/embed/embed.h>
#include <yurba/html/net/curl.h>

namespace yurba
{
	namespace embed
	{
		inline std::shared_ptr<html::net::transport> curl_transport()
		{
			return html::net::curl_transport();
		}
	} // namespace embed
} // namespace yurba
