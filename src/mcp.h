/* Minimal read-only stdio MCP server for langc (S10 U3, Q-S10-3 (a)). */
#ifndef GRAFT_MCP_H
#define GRAFT_MCP_H

#include <stdio.h>

#include "front/check.h"

typedef struct {
  const char *db_path;
  CheckMode mode;
} McpConfig;

/* Serves newline-delimited JSON-RPC 2.0 MCP requests from IN to OUT.
   Returns 0 on EOF, or 2 on a write or startup memory failure. */
int mcp_serve(const McpConfig *cfg, FILE *in, FILE *out);

#endif
