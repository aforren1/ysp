function test_mex_serial()
%TEST_MEX_SERIAL  Checks of the ysp_serial MEX function. Runs in MATLAB and
%   in Octave. Prints PASS, or stops with the error of the first check that
%   failed.
%
%   Build first (run build.m), then from this directory:  test_mex_serial
%
%   No port is needed for the argument, handle, name and signature checks.
%   With YSP_TEST_PTY set to the slave of a pseudo-terminal pair (Linux,
%   macOS: tests/loopback/pty_pair.py prints two), the settings are read
%   back from an open port and 'purge' takes its names. With
%   YSP_TEST_ECHO_PORT set to the port of an echo board (firmware/ysp_echo),
%   the async reader also runs on a 2000-line stream.

    here = fileparts(mfilename('fullpath'));
    addpath(here);
    global YSP_SERIAL_CHECKS %#ok<GVMIS>
    YSP_SERIAL_CHECKS = 0;

    [v, hv] = ysp_serial('version');
    check(strcmp(v, '3.0.0') && ischar(hv) && ~isempty(hv), 'ysp_serial version %s', v);
    lst = ysp_serial('list');
    check(isempty(lst) || isfield(lst, 'driver'), 'list has driver');
    % Seconds: 'now' advances by about the pause, not by 1e3 or 1e6 of it.
    t1 = ysp_serial('now');
    pause(0.05);
    t2 = ysp_serial('now');
    check(t2 - t1 > 0.04 && t2 - t1 < 1, 'now is not in seconds: %g for a 0.05 s pause', t2 - t1);
    expect_error('ysp_serial:usage', @() ysp_serial('now_us'));
    % v1 settings are refused, not dropped; NaN, negative and Inf where it
    % is not allowed are refused before any port is touched.
    nodev = 'ysp-test-no-such-port';
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('write_timeout_ms', 100)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('write_timeout', NaN)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('write_timeout', -1)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('rt_runtime', Inf)));
    % A handle that was never opened: every async call refuses.
    bad = uint64(2^40);
    expect_error('ysp_serial:handle', @() ysp_serial('async_start', bad));
    expect_error('ysp_serial:handle', @() ysp_serial('async_read', bad));
    expect_error('ysp_serial:handle', @() ysp_serial('async_stop', bad));
    expect_error('ysp_serial:handle', @() ysp_serial('lines', bad));
    expect_error('ysp_serial:usage', @() ysp_serial('async_read'));

    % ---- names only (docs/bindings.md, "One way: enums") ----
    % A name in any case reaches the open, which fails for the missing port;
    % a number, an unknown name or a cell is refused first.
    for p = {'none', 'odd', 'even', 'mark', 'space', 'EVEN', 'Odd'}
        expect_error('ysp_serial:open', @() ysp_serial('open', nodev, struct('parity', p{1})));
    end
    for f = {'none', 'rtscts', 'xonxoff', 'RTSCTS'}
        expect_error('ysp_serial:open', @() ysp_serial('open', nodev, struct('flow', f{1})));
    end
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('parity', 2)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('parity', 'evn')));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('parity', {{'even'}})));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('flow', 1)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('flow', 'hardware')));
    msg = error_message(@() ysp_serial('open', nodev, struct('parity', 'evn')));
    check(isequal(listed(msg), {'none', 'odd', 'even', 'mark', 'space'}), 'parity names in the refusal: %s', msg);
    msg = error_message(@() ysp_serial('open', nodev, struct('flow', 'x')));
    check(isequal(listed(msg), {'none', 'rtscts', 'xonxoff'}), 'flow names in the refusal: %s', msg);
    % stop_bits is a count, 1 or 2, as data_bits is
    expect_error('ysp_serial:open', @() ysp_serial('open', nodev, struct('stop_bits', 2)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('stop_bits', 3)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', nodev, struct('stop_bits', 'two')));

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_serial": {');
    check(~isempty(k0), 'signatures: a ysp_serial entry');
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 23 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        m = error_message(@() ysp_serial(cmds{i}));
        check(isempty(strfind(m, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
    end
    purge_sig = sig_choices(ent, 'which');

    % ---- an open port: a pseudo-terminal ----
    pty = getenv('YSP_TEST_PTY');
    if isempty(pty)
        fprintf('ysp_serial %s: no pty (set YSP_TEST_PTY for the settings and purge names)\n', v);
    else
        h = ysp_serial('open', pty, struct('parity', 'Even', 'stop_bits', 2, 'flow', 'none'));
        c = onCleanup(@() ysp_serial('close', h));
        inf0 = ysp_serial('info', h);
        check(strcmp(inf0.parity, 'even') && inf0.stop_bits == 2 && strcmp(inf0.flow, 'none'), ...
              'info gives names: %s %g %s', inf0.parity, inf0.stop_bits, inf0.flow);
        check(any(strcmp(inf0.async_policy, {'none', 'deadline', 'time_constraint', 'fifo', 'time_critical', ...
                                              'normal', 'below_normal'})), 'async_policy %s', inf0.async_policy);
        try
            L = ysp_serial('lines', h);
            check(iscell(L) && all(ismember(L, {'cts', 'dsr', 'ri', 'dcd'})), 'lines is a cell of names');
        catch e
            check(strcmp(e.identifier, 'ysp_serial:io'), 'lines on a pty: %s', e.identifier);  % no modem lines
        end
        for w = {'rx', 'tx', 'both', 'RX'}
            ysp_serial('purge', h, w{1});
        end
        expect_error('ysp_serial:arg', @() ysp_serial('purge', h, 1));
        msg = error_message(@() ysp_serial('purge', h, 'all'));
        check(isequal(listed(msg), {'rx', 'tx', 'both'}) && isequal(purge_sig, {'rx', 'tx', 'both'}), ...
              'signatures: purge names (%s)', msg);
        ysp_serial('async_start', h);
        expect_error('ysp_serial:async', @() ysp_serial('purge', h, 'rx'));
        ysp_serial('purge', h, 'TX');                 % writer role: allowed
        ysp_serial('async_stop', h);
        clear c;
        fprintf('ysp_serial %s on the pty %s: ok\n', v, pty);
    end

    port = getenv('YSP_TEST_ECHO_PORT');
    if isempty(port)
        fprintf('ysp_serial %s: no echo port (set YSP_TEST_ECHO_PORT for the async stream check)\n', v);
    else
        echo_stream(port, v);
    end
    fprintf('PASS (%d checks)\n', YSP_SERIAL_CHECKS);
end

function echo_stream(port, v)
    h = ysp_serial('open', port);
    c = onCleanup(@() ysp_serial('close', h));
    % 2.2.0: the driver, and the extra DTR request on usbser.sys only
    inf0 = ysp_serial('info', h);
    if ispc
        check(~isempty(inf0.driver) && inf0.rts_via_dtr == strcmpi(inf0.driver, 'usbser'), ...
              'driver %s, rts_via_dtr %d', inf0.driver, inf0.rts_via_dtr);
    else
        check(isempty(inf0.driver) && ~inf0.rts_via_dtr, 'driver on POSIX');
    end
    ysp_serial('write', h, uint8(sprintf('x\n')));
    pause(0.05);
    ysp_serial('purge', h, 'rx');
    expect_error('ysp_serial:arg', @() ysp_serial('read', h, 1, NaN));
    expect_error('ysp_serial:arg', @() ysp_serial('read', h, 1, -0.5));
    tr = ysp_serial('now');
    check(isempty(ysp_serial('read', h, 1, 0.05)), 'read with nothing sent');
    tr = ysp_serial('now') - tr;
    check(tr > 0.04 && tr < 0.5, 'read timeout of 0.05 s took %g s', tr);
    expect_error('ysp_serial:async', @() ysp_serial('async_read', h));
    expect_error('ysp_serial:async', @() ysp_serial('async_stop', h));
    expect_error('ysp_serial:arg', @() ysp_serial('async_start', h, 10, 0));
    ysp_serial('async_start', h, 10, 4096, 64);
    expect_error('ysp_serial:async', @() ysp_serial('async_start', h));
    expect_error('ysp_serial:async', @() ysp_serial('read', h, 1, 0));
    expect_error('ysp_serial:arg', @() ysp_serial('pulse', h, 1, 0, NaN));
    expect_error('ysp_serial:arg', @() ysp_serial('pulse', h, 1, 0, Inf));
    expect_error('ysp_serial:async', @() ysp_serial('available', h));
    expect_error('ysp_serial:async', @() ysp_serial('purge', h, 'rx'));
    ysp_serial('purge', h, 'tx');                 % writer role: allowed
    n = 2000;
    t0 = ysp_serial('now');
    ysp_serial('write', h, uint8(sprintf('s 1000 %d\n', n)));
    lines = {}; te = []; tf = [];
    while numel(lines) < n && ysp_serial('now') - t0 < 5
        pause(0.05);
        [L, a, b] = ysp_serial('async_read', h);
        lines = [lines; L]; te = [te; a]; tf = [tf; b]; %#ok<AGROW>
    end
    st = ysp_serial('async_stop', h);
    check(numel(lines) == n, 'async lines %d of %d', numel(lines), n);
    check(all(cellfun(@numel, lines) == 26) && all(cellfun(@(r) r(1) == uint8('A') && r(end) == 10, lines)), ...
          'async line contents');
    k = cellfun(@(r) str2double(char(r(16:25))), lines);
    check(isequal(k(:)', 1:n), 'async line order');
    check(all(diff(te) >= 0) && all(tf <= te) && all(te > t0), 'async stamps');
    check(st.dropped == 0 && st.overlong == 0 && st.pending == 0 && isempty(st.error), 'async_stop stats');
    expect_error('ysp_serial:async', @() ysp_serial('async_read', h));
    % After the stop the MATLAB thread is the reader again, with no latched
    % wake left behind: a read times out quietly.
    r = ysp_serial('read', h, 1, 0.02);
    check(isempty(r), 'read after async_stop');
    % Too small a ring: lines are dropped and counted, never overwritten.
    ysp_serial('async_start', h, 10, 16, 64);
    ysp_serial('write', h, uint8(sprintf('s 1000 200\n')));
    pause(0.5);
    L = ysp_serial('async_read', h);
    st = ysp_serial('async_stop', h);
    check(numel(L) == 16 && st.dropped == 184, 'ring overflow: %d kept, %d dropped', numel(L), st.dropped);
    % close stops a running reader.
    ysp_serial('async_start', h);
    clear c;
    fprintf('ysp_serial %s async on %s: ok\n', v, port);
end

function c = choices(list)
    % "'a', 'b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_+]+)''', 'tokens'), 'UniformOutput', false);
end

function c = listed(msg)
    % the names a refusal lists after "one of"
    k = strfind(msg, 'one of');
    c = {};
    if ~isempty(k), c = choices(msg(k(1):end)); end
end

function c = sig_choices(ent, name)
    % the choices of the argument called name in an entry
    t = regexp(ent, ['"name": "' name '",\s*"kind": "[a-z]+",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'], 'tokens');
    c = {};
    if ~isempty(t), c = choices(t{1}{1}); end
end

function ent = entry(txt, k)
    % the text of the JSON object that starts at the first brace after k
    b = k - 1 + strfind(txt(k:end), '{');
    b = b(1);
    depth = 0;
    for i = b:numel(txt)
        if txt(i) == '{', depth = depth + 1; elseif txt(i) == '}', depth = depth - 1; end
        if depth == 0, break; end
    end
    ent = txt(b:i);
end

function m = error_message(f)
    m = '';
    try
        f();
    catch e
        m = e.message;
    end
end

function check(ok, fmt, varargin)
    global YSP_SERIAL_CHECKS %#ok<GVMIS>
    if ~ok
        error('test_mex_serial:fail', ['FAIL: ' fmt], varargin{:});
    end
    YSP_SERIAL_CHECKS = YSP_SERIAL_CHECKS + 1;
end

function expect_error(id, f)
    try
        f();
    catch err
        check(strcmp(err.identifier, id), 'got %s (%s), expected %s', err.identifier, err.message, id);
        return;
    end
    check(false, 'no error, expected %s', id);
end
