/****************************************************************************/
//    Original author: kode54                                               //
/****************************************************************************/

#include "circular_buffer.h"
#include <algorithm>

auto constexpr silence_threshold = 8;

CircularBuffer::CircularBuffer(unsigned int p_size) :
	buffer(p_size), readptr(0), writeptr(0), used(0), size(p_size), silent_tail(0)
{
}

unsigned CircularBuffer::data_available() const noexcept
{
	return used;
}

unsigned CircularBuffer::free_space() const noexcept
{
	return size - used;
}

bool CircularBuffer::write(const int16_t* src, unsigned int count)
{
	if (count > free_space()) {
		return false;
	}

	unsigned int tail = 0;
	while (tail < count && src[count - 1 - tail] >= -silence_threshold && src[count - 1 - tail] <= silence_threshold) {
		++tail;
	}
	silent_tail = tail == count ? silent_tail + count : tail;

	while (count) {
		unsigned delta = size - writeptr;
		if (delta > count) {
			delta = count;
		}
		std::copy(src, src + delta, buffer.begin() + writeptr);
		used += delta;
		writeptr = (writeptr + delta) % size;
		src += delta;
		count -= delta;
	}

	return true;
}

unsigned CircularBuffer::read(int16_t* dst, unsigned int count)
{
	unsigned done = 0;
	for (;;) {
		unsigned delta = size - readptr;
		if (delta > used) delta = used;
		if (delta > count) delta = count;
		if (!delta) break;

		std::copy(buffer.begin() + readptr, buffer.begin() + readptr + delta, dst);
		dst += delta;
		done += delta;
		readptr = (readptr + delta) % size;
		count -= delta;
		used -= delta;
	}
	if (silent_tail > used) {
		silent_tail = used;
	}
	return done;
}

unsigned CircularBuffer::skip(unsigned int count) noexcept
{
	if (count > used) {
		count = used;
	}
	if (count > 0) {
		readptr = (readptr + count) % size;
		used -= count;
		if (silent_tail > used) {
			silent_tail = used;
		}
	}
	return count;
}

void CircularBuffer::reset() noexcept
{
	readptr = writeptr = used = silent_tail = 0;
}

void CircularBuffer::resize(unsigned int p_size)
{
	size = p_size;
	buffer.assign(p_size, 0);
	reset();
}

// True when every buffered (not yet read) sample is within the silence threshold
bool CircularBuffer::test_silence() const noexcept
{
	return silent_tail >= used;
}
