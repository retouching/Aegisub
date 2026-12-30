// Copyright (c) 2026, Aegisub Sakiko Edition contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

/// @file launch.cpp
/// @brief Starts Aegisub from the MCP server

#include "launch.h"

#include <libaegisub/exception.h>
#include <libaegisub/fs.h>
#include <libaegisub/util.h>

#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace {
agi::fs::path ThisProgram() {
#ifdef _WIN32
	std::wstring path(32768, L'\0');
	path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
	return agi::fs::path(std::filesystem::path(path));
#elif defined(__APPLE__)
	uint32_t size = 0;
	_NSGetExecutablePath(nullptr, &size);
	std::string path(size, '\0');
	_NSGetExecutablePath(path.data(), &size);
	return agi::fs::path(std::filesystem::canonical(path.c_str()));
#else
	return agi::fs::path(std::filesystem::read_symlink("/proc/self/exe"));
#endif
}

#ifdef _WIN32
void Start(agi::fs::path const& program) {
	auto command = L"\"" + program.wstring() + L"\"";
	auto directory = program.parent_path().wstring();
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION process;

	// Clients may run this in a job which ends all processes in it when the
	// conversation is over. Not all jobs can be left.
	for (DWORD flags : {CREATE_BREAKAWAY_FROM_JOB, 0}) {
		if (CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, false, flags | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, directory.c_str(), &startup, &process)) {
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			return;
		}
	}
	throw agi::EnvironmentError(agi::util::ErrorString(GetLastError()));
}
#else
[[noreturn]] void Exec(const char *program) {
#ifndef __APPLE__
	// Some clients don't pass the environment on, and nothing can be shown
	// without it. The user's service manager has that of their session.
	if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) {
		if (!getenv("XDG_RUNTIME_DIR"))
			setenv("XDG_RUNTIME_DIR", ("/run/user/" + std::to_string(getuid())).c_str(), 1);
		execlp("systemd-run", "systemd-run", "--user", "--quiet", "--collect", program, nullptr);
	}
#endif
	execl(program, program, nullptr);
	_exit(errno);
}

void Start(agi::fs::path const& program) {
	auto path = program.string();
	int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);

	// The intermediate process exits at once, so that Aegisub isn't a child of
	// this one, nor in its session, and outlives it
	pid_t child = fork();
	if (child == 0) {
		setsid();
		pid_t grandchild = fork();
		if (grandchild != 0) _exit(grandchild < 0 ? errno : 0);
		// The standard output belongs to the MCP client
		dup2(devnull, STDIN_FILENO);
		dup2(devnull, STDOUT_FILENO);
		dup2(devnull, STDERR_FILENO);
		Exec(path.c_str());
	}
	int error = errno;
	close(devnull);
	if (child < 0) throw agi::EnvironmentError(std::strerror(error));

	int status = 0;
	waitpid(child, &status, 0);
	if (WIFEXITED(status) && WEXITSTATUS(status))
		throw agi::EnvironmentError(std::strerror(WEXITSTATUS(status)));
}
#endif
}

void LaunchAegisub() {
	auto program = ThisProgram();
	program = program.parent_path()/("aegisub" + program.extension().string());
	if (!agi::fs::FileExists(program))
		throw agi::EnvironmentError(program.string() + " doesn't exist");
	Start(program);
}
