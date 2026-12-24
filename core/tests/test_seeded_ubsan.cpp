// THROWAWAY seeded fault for T27 acceptance: signed integer overflow. DO NOT MERGE.
#include <climits>
int main(int argc, char**) {
  int x = INT_MAX;
  x += argc;  // argc == 1: INT_MAX + 1 is undefined behaviour
  return x == 0;
}
