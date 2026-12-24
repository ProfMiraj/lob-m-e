// THROWAWAY seeded fault for T27 acceptance: heap-buffer-overflow. DO NOT MERGE.
int main(int argc, char**) {
  int* a = new int[2]{1, 2};
  int v = a[argc + 1];  // argc == 1, reads a[2]: one past the end
  delete[] a;
  return v == 12345;
}
