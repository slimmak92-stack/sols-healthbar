#pragma once
// Stand-in for the host's server trust check. OwnBubble only draws text a trusted server asked for.
namespace servertrust {
enum State { Unknown = 0, Untrusted = 1, Trusted = 2 };
inline State g_state = Trusted;           // nothing feeds OwnBubble in this project, so this is inert
inline State Get() { return g_state; }
}
