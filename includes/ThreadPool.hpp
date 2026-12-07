#pragma once
#include "ft_vox.hpp"
#include <functional>

// Background CPU work (generation, meshing) yields to the render thread, so a
// full load cannot preempt frames; with an idle render thread it still uses every core.
void lowerCurrentThreadPriority();

class ThreadPool {
public:
	ThreadPool(size_t numThreads);
	~ThreadPool();

	template<class F, class... Args>
	auto enqueue(F&& f, Args&&... args) 
		-> std::future<typename std::invoke_result<F, Args...>::type> {
		using return_type = typename std::invoke_result<F, Args...>::type;

		auto task = std::make_shared<std::packaged_task<return_type()>>(
			std::bind(std::forward<F>(f), std::forward<Args>(args)...)
		);

		std::future<return_type> res = task->get_future();
		{
			std::unique_lock<std::mutex> lock(queueMutex);
			tasks.emplace([task]() { (*task)(); });
		}
		condition.notify_one();
		return res;
	}

	size_t workerCount() const { return workers.size(); }
	void joinThreads();

private:
	std::vector<std::thread> workers;
	std::queue<std::function<void()>> tasks;

	std::mutex queueMutex;
	std::condition_variable condition;
	bool stop;
};
