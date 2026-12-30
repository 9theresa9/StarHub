#pragma once
#include "Platform/Linux/communication/config.hpp"
#include "Platform/Linux/os/fd.hpp"
#include <ctime>
#include <sys/types.h>

namespace cp::host {
/** @brief 只从同一个已打开的源文件校验和复制，传输库读取不可写的内存文件。 */
class CredentialFile {
	struct Revision {
		dev_t device;
		ino_t inode;
		std::time_t seconds;
		long nanos;
		bool operator==(const Revision &) const = default;
	};
	Fd snapshot;
	Revision source{};
public:
	CredentialFile(const std::string &path, bool secret);
	std::string path() const;
	bool same_source(const CredentialFile &other) const { return source == other.source; }
};

struct Identity {
	CredentialFile ca, certificate, key;
	CommunicationConfig transport;
	std::time_t begins = 0, expires = 0;

	explicit Identity(const CommunicationConfig &source);
	bool valid(std::time_t now) const { return now != -1 && begins <= now && now < expires; }
	bool same_source(const Identity &other) const;
};
}
