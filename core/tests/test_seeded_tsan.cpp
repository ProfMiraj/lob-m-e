// THROWAWAY seeded fault for T27 acceptance: data race on a plain int. DO NOT MERGE.
#include <thread>
int counter = 0;
int main() {
  std::thread t([] { for (int i = 0; i < 1000; ++i) ++counter; });
  for (int i = 0; i < 1000; ++i) ++counter;
  t.join();
  return counter == -1;
}
