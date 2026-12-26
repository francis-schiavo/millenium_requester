#pragma once

#include <mr/core/model.h>
#include <string>

namespace mr::core {

/// Renders an already variable-resolved request as a `curl` command for POSIX shells.
///
/// The first line is `curl '<url>'`; every further option sits on its own line after a
/// ` \` continuation, in the order `--request`, `--header`..., body arguments,
/// `--location`, `--insecure`, `--max-time`, `--cert`, `--key`, `--proxy` or `--noproxy '*'`
/// (Manual and None proxy modes; System adds nothing). The client key's passphrase is not
/// exported. A body's content type counts only for Json, Raw and File bodies. All values are
/// single-quoted (`'` becomes
/// `'\''`), so pasting the command into bash or zsh sends the same bytes. There is no
/// trailing newline. A Content-Type header is added for Json, Raw and File bodies when
/// no enabled header already sets one.
///
/// A HEAD request always becomes `--head` and its body is left out (HEAD sends no body).
std::string toCurl(const Request& resolved);

/// True when `toCurl` leaves out a body that the request has: a HEAD request whose body would
/// otherwise be sent.
bool curlLeavesOutBody(const Request& resolved);

} // namespace mr::core
