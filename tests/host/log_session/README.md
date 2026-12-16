# log_session host tests

Exercises the **production** `main/log_session.c` filename allocator on the
host with disposable `/tmp` fixtures. Covers: free-name passthrough,
`_2`/`_3` collision chain, byte-identical preservation of pre-existing
sessions, temp-name form, invalid arguments, small-buffer refusal, and
namespace exhaustion.

Run: `sh run.sh` (needs only host `gcc`; exit 0 = all pass).

Scope limit: this proves the naming policy, not SPIFFS power-loss
behavior — POSIX `stat`/`rename` semantics differ from SPIFFS, which has
no journaling. On-device, the durable unit is a closed and renamed file;
a file open for writing across a power loss may lose its tail.
