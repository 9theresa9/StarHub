#include "RTE/session.hpp"
#include <cassert>

namespace {
struct Sink final : cp::Outputs {
	void publish(cp::Event) override {}
	void report(cp::Fault, bool) override {}
};
}

/** @brief 不连接任何传输，验证登录、队头确认、断链与重连。
 * @return 断言通过时返回零
 */
int main()
{
	using namespace cp;
	SessionManager session;
	Sink sink;
	bsw::NvM memory;
	std::vector<std::string> messages;
	session.enable(false);
	session.link(true, 0);
	session.run(0, memory, sink, messages);
	assert(session.take().value().kind == MessageKind::login);
	assert(session.login(1));
	assert(memory.push("sample"));
	session.run(2, memory, sink, messages);
	const auto first = session.take().value();
	assert(first.sequence == 1 && session.current(first));
	assert(!session.ack(2, memory, sink));
	session.run(3002, memory, sink, messages);
	assert(session.state().retries() == 1 && memory.pending_peak == 1);
	bsw::NvM recovered;
	recovered.restore(memory.encode());
	assert(recovered.pending_peak == 1 && recovered.pending.size() == 1);
	session.link(false, 3003);
	assert(session.state().retries() == 0);
	assert(!session.current(first) && !session.take() && memory.pending.size() == 1);
	session.link(true, 3004);
	assert(session.login(3005));
	session.run(3006, memory, sink, messages);
	assert(session.ack(1, memory, sink));
	assert(memory.pending.empty() && messages.empty());
	assert(memory.pending_peak == 1 && session.state().retries() == 0);
	return 0;
}
