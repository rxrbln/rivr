-- MAME autoboot script of tests/i860/batch.sh: watches the guest's console
-- (writes to the UART A transmit register) for the batch init's lines and
-- exits MAME on completion, fatal errors, a kernel panic or a stall.
-- Copyright (C) 2026 René Rebe <rene@exactco.de>
-- SPDX-License-Identifier: GPL-2.0-only
local done = "rivr-i860: done " .. (os.getenv("I860_BATCH_NONCE") or "")
-- emulated seconds until the first line, and between progress lines
local deadline = tonumber(os.getenv("I860_BOOT_SECONDS") or "120")
local stall = tonumber(os.getenv("I860_STALL_SECONDS") or "60")
local machine = manager.machine
local line, result, stop_at, first = {}, nil, nil, true

local function finish(status, delay)
	if not result then
		result = status
		stop_at = machine.time:as_double() + delay
	end
end

local function on_line(s)
	if first then
		print(string.format("rivr-i860-batch: kernel console after %.1f emulated seconds", machine.time:as_double()))
		first = false
	end
	-- the UART divisor latch shares the address: skip its bytes before the text
	local p = s:find("rivr-i860: ", 1, true)
	if p then
		s = s:sub(p)
		deadline = machine.time:as_double() + stall
		if s:sub(12, 17) == "start " then
			print(string.format("rivr-i860-batch: booted after %.1f emulated seconds", machine.time:as_double()))
		elseif s == done then
			finish("done", 0)
		elseif s:sub(12, 17) == "fatal:" then
			finish("fatal", 0)
		end
	elseif s:find("Kernel panic", 1, true) then
		-- let the panic message reach the console log
		finish("panic", 2)
	end
end

thr_tap = machine.devices[":maincpu"].spaces["program"]:install_write_tap(0x1e000600, 0x1e000607, "rivr-thr",
	function(offset, data, mask)
		for lane = 0, 7 do
			if (mask >> (8 * lane)) & 0xff ~= 0 then
				local c = (data >> (8 * lane)) & 0xff
				if c == 10 then
					on_line(table.concat(line))
					line = {}
				elseif c ~= 13 and #line < 512 then
					line[#line + 1] = string.char(c)
				end
				break
			end
		end
	end)

emu.register_periodic(function()
	local t = machine.time:as_double()
	if not result and t > deadline then
		finish("timeout", 0)
	end
	if result and t >= stop_at then
		print(string.format("rivr-i860-batch: result: %s after %.1f emulated seconds", result, t))
		result = "exiting"
		stop_at = math.huge
		machine:exit()
	end
end)
