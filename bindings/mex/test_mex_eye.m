function test_mex_eye()
%TEST_MEX_EYE  Key checks of the ysp_eye MEX function on the fake
%   libeyelink_core compiled into it ('open' with fake = true), and on the
%   mouse emulation (backend 'mouse'): no tracker.
%   Runs in MATLAB and in Octave. Prints PASS with the number of checks, or
%   stops with the error of the first check that failed. Build first (run
%   build.m), then from this directory: test_mex_eye. It also prints the
%   cost of one 'newest_row' and one 'newest' call on this machine.

    global YSP_EYE_CHECKS %#ok<GVMIS>
    YSP_EYE_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_eye('version');
    fprintf('ysp_eye %s (ysp/eye.h %s)\n', bv, hv);
    c = ysp_eye('constants');
    check(c.EYELINK == 1 && c.RUNNING == 2 && c.CAL_RESULT == 7 && c.KIND_EYE == 6 && c.EYE_FIXATION == 1 && ...
          c.EYE_SACCADE == 2 && c.DEVTICKS == 16, 'constants');
    check(strcmp(ysp_eye('strerror', c.ERR_NA), 'not applicable to this tracker'), 'strerror');
    t0 = ysp_eye('now');
    check(t0 > 0 && abs(ysp_eye('now') - t0) < 1, 'now');

    % ---- arguments ----
    ysp_eye('fake_reset');
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'tobii')));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'device', 0)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'stream', 1000)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'neon', 'fake', true)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'probe', -1)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'colour', 1)));
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'neon')));   % no address
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'serial', 'SN-1')));   % EyeLink reports no serial (1.1.0)

    % ---- open, RUNNING, info ----
    h = open_fake(struct());
    check(ysp_eye('wait_running', h, 3), 'RUNNING: %s', ysp_eye('error', h));
    [st, sn] = ysp_eye('state', h);
    check(st == c.RUNNING && strcmp(sn, 'running'), 'state');
    info = ysp_eye('info', h);
    check(info.units == c.UNITS_SCREEN_PX && info.calibration && info.fake && info.backend == c.EYELINK, 'info');
    check(ischar(info.serial) && isempty(info.serial), 'info.serial (1.1.0): libeyelink_core reports none');
    check(numel(info.lib) >= 4 && strcmp(info.lib(end-3:end), 'fake'), 'info.lib: %s', info.lib);
    src = ysp_eye('source', h);
    check(src.tier == c.TIER_UNKNOWN, 'source');
    expect_error('ysp_eye:open', @() open_fake(struct()));   % one EyeLink connection
    expect_error('ysp_eye:busy', @() ysp_eye('fake_reset'));   % a tracker is open on the fake
    check(ysp_eye('wait_running', h, Inf), 'wait_running with Inf');
    expect_error('ysp_eye:arg', @() ysp_eye('wait_running', h, -1));
    expect_error('ysp_eye:arg', @() ysp_eye('wait', h, NaN));

    % ---- newest and the stream ----
    check(isempty(ysp_eye('newest_row', h)) && isempty(ysp_eye('newest', h)), 'no samples before the recording');
    ysp_eye('record_start', h);
    [r, rn] = ysp_eye('record_state', h);
    check(r == c.RECORD_ON && strcmp(rn, 'ON'), 'record_state: %s', rn);
    check(wait_until(@() ~isempty(ysp_eye('newest_row', h)), 3), 'a sample');
    pause(0.5);
    g = ysp_eye('newest_row', h);
    check(numel(g) == 14, 'newest_row: 14 values');
    % the fake's gaze encodes its own time: a torn copy shows
    check(g(4) == g(2) + 1 && g(5) == g(3) + 2, 'newest_row: right = left + (1, 2)');
    check(bitand(g(13), c.LEFT) > 0 && bitand(g(13), c.RIGHT) > 0, 'flags: both eyes');
    check(ysp_eye('now') - g(1) >= 0 && ysp_eye('now') - g(1) < 0.1, 'newest_row: t is recent');
    s = ysp_eye('newest', h);
    check(isa(s.t_ns, 'int64') && isa(s.dev_ns, 'int64') && abs(double(s.t_ns) / 1e9 - s.t) < 1e-6, 'newest: t_ns');
    check(isequal(size(s.x), [1 2]) && s.x(2) == s.x(1) + 1 && s.y(2) == s.y(1) + 2, 'newest: [left right]');
    ok = true;
    for i = 1:2000
        g = ysp_eye('newest_row', h);
        ok = ok && g(4) == g(2) + 1 && g(5) == g(3) + 2;
    end
    check(ok, 'newest_row: never torn');
    % the frame loop's cost: printed, not checked (CI machines vary)
    n = 20000;
    tic; for i = 1:n, g = ysp_eye('newest_row', h); end; tr = toc / n; %#ok<NASGU>
    tic; for i = 1:n, s = ysp_eye('newest', h); end; ts = toc / n;
    tic; for i = 1:n, x = ysp_eye('now'); end; tn = toc / n; %#ok<NASGU>
    fprintf('per call: newest_row %.2f us, newest %.2f us, now %.2f us\n', tr * 1e6, ts * 1e6, tn * 1e6);
    ysp_eye('record_stop', h);
    S = ysp_eye('samples', h);
    m = numel(S.t);
    check(m >= 400, 'samples: %d', m);
    check(isequal(size(S.x), [m 2]) && isequal(size(S.ppd), [m 2]) && isa(S.t_ns, 'int64'), 'samples: columns');
    check(isequal(S.seq', S.seq(1):S.seq(1) + m - 1), 'samples: no gap');
    check(all(diff(S.t) >= 0) && all(S.x(:, 2) == S.x(:, 1) + 1), 'samples: order, gaze');
    check(isempty(getfield(ysp_eye('samples', h), 't')), 'samples: drained');
    stats = ysp_eye('stats', h);
    check(stats.stream_dropped == 0 && stats.samples >= m && stats.stream_capacity == 16384, 'stats');

    % ---- events ----
    % the recordings above queued events; the fake sends none while it does not record
    pause(0.05);
    check(ysp_eye('clear', h) > 0, 'clear: the events of the recordings above');
    ev = ysp_eye('events', h);
    check(isstruct(ev) && isempty(ev) && isfield(ev, 't'), 'events: an empty struct with the fields');
    ysp_eye('record_start', h);
    t1 = tic;
    % the recording starts anywhere in the fake's 250 ms fixation and
    % saccade cycle: wait for a whole fixation and a saccade's end
    while toc(t1) < 3 && ~(any([ev.type] == c.PRESS & [ev.control] == c.EYE_FIXATION) && ...
                           any([ev.type] == c.RELEASE & [ev.control] == c.EYE_FIXATION) && ...
                           any([ev.type] == c.RELEASE & [ev.control] == c.EYE_SACCADE))
        ev = [ev, ysp_eye('wait', h, 0.2)]; %#ok<AGROW>
    end
    ysp_eye('record_stop', h);
    check(~isempty(ev), 'events');
    names = fieldnames(ev);
    check(isequal(names', {'t', 't_ns', 'device', 'control', 'code', 'mods', 'kind', 'type', 'flags', 'stamp', ...
                           'unc', 'x', 'y', 'value', 'aux', 'ticks'}), 'event field order');
    check(all([ev.kind] == c.KIND_EYE) && all([ev.device] == 1) && all(bitand([ev.flags], c.DEVTICKS) > 0), ...
          'event fields');
    check(any([ev.control] == c.EYE_FIXATION & [ev.type] == c.PRESS) && ...
          any([ev.control] == c.EYE_FIXATION & [ev.type] == c.RELEASE), 'fixation start and end');
    check(ysp_eye('clear', h) >= 0 && ysp_eye('pending', h) == 0, 'clear');

    % ---- marks ----
    n0 = numel(ysp_eye('fake_messages'));
    check(ysp_eye('mark', h, 'TARGET_ON') >= 1, 'mark');
    ysp_eye('mark', h, 'PAST', ysp_eye('now') - 0.010);
    ysp_eye('mark', h, '12 apples');
    ahead = ysp_eye('now') + 0.3;
    ysp_eye('mark', h, 'AHEAD', ahead);
    check(wait_until(@() numel(ysp_eye('fake_messages')) >= n0 + 4, 2), 'marks sent');
    msgs = ysp_eye('fake_messages');
    msgs = msgs(n0 + 1:end);
    check(~isempty(regexp(msgs(1).text, '^(\d+ )?TARGET_ON$', 'once')), 'mark text: %s', msgs(1).text);
    tok = regexp(msgs(2).text, '^(\d+) PAST$', 'tokens', 'once');
    check(~isempty(tok) && str2double(tok{1}) >= 10 && str2double(tok{1}) <= 40, 'mark in the past: %s', msgs(2).text);
    check(~isempty(regexp(msgs(3).text, '^\d+ 12 apples$', 'once')), 'a number-led mark: %s', msgs(3).text);
    check(msgs(4).t >= ahead - 0.001, 'a mark ahead waits for its time');
    expect_error('ysp_eye:arg', @() ysp_eye('mark', h, repmat('x', 1, 233)));
    expect_error('ysp_eye:arg', @() ysp_eye('mark', h, 'x', -1));

    % ---- commands and files ----
    check(strcmp(ysp_eye('command', h, 'x = 1'), 'ok x = 1'), 'command');
    expect_error('ysp_eye:tracker', @() ysp_eye('command', h, 'bad thing'));
    check(isempty(ysp_eye('command', h, 'y = 2', 0)), 'command queued');
    check(wait_until(@() getfield(ysp_eye('stats', h), 'last_result') == c.OK, 2), 'queued command done');
    expect_error('ysp_eye:arg', @() ysp_eye('file_open', h, 'toolongname.edf'));
    ysp_eye('file_open', h, 'S01.edf');
    check(getfield(ysp_eye('fake_state'), 'file_open') == 1, 'file open');
    ysp_eye('file_close', h);
    dest = [tempname() '.edf'];
    check(ysp_eye('file_receive', h, '', dest) == 4096, 'file_receive: bytes');
    d = dir(dest);
    check(~isempty(d) && d.bytes == 4096, 'file_receive: the file');
    delete(dest);
    expect_error('ysp_eye:arg', @() ysp_eye('file_receive', h, '', dest, 0));

    % ---- calibration: a poll loop to RESULT, then keep or discard ----
    expect_error('ysp_eye:arg', @() ysp_eye('cal_start', h, 'dance'));
    [cr, targets] = cal_run(h, c, 'calibrate', 0, 0, true);
    check(cr.state == c.CAL_RESULT && strcmp(cr.state_name, 'RESULT') && cr.result == 0, 'calibrate: RESULT');
    check(size(targets, 1) == 5 && any(targets(:, 1) == 960 & targets(:, 2) == 540), 'calibrate: 5 targets');
    fs = ysp_eye('fake_state');
    check(fs.accepts == 5 && fs.cal_applied == 0, 'calibrate: nothing applied before the keep');
    ysp_eye('cal_accept', h);   % keep: Enter at the result screen
    check(cal_next(h, c.CAL_RESULT).state == c.CAL_DONE && getfield(ysp_eye('fake_state'), 'cal_applied') == 1, 'keep');
    [cr, targets] = cal_run(h, c, 'validate', 0, 0, true);
    check(cr.state == c.CAL_RESULT && size(targets, 1) == 5 && abs(cr.err_mean - 0.35) < 1e-6 && ...
          abs(cr.err_max - 0.81) < 1e-6 && ~isempty(strfind(cr.message, 'GOOD')), 'validate: RESULT'); %#ok<STREMP>
    ysp_eye('cal_stop', h);   % discard: Escape
    check(cal_next(h, c.CAL_RESULT).state == c.CAL_ABORTED && getfield(ysp_eye('fake_state'), 'cal_discards') == 1, 'discard');
    [cr, targets] = cal_run(h, c, 'drift', 960, 540, true);
    check(cr.state == c.CAL_RESULT && isequal(targets, [960 540]) && abs(cr.err_mean - 0.11) < 1e-6, 'drift');
    ysp_eye('cal_accept', h);
    check(cal_next(h, c.CAL_RESULT).state == c.CAL_DONE && getfield(ysp_eye('fake_state'), 'applies') == 1, 'drift: applied');
    [cr, targets] = cal_run(h, c, c.CAL_CALIBRATE, 0, 0, false);
    check(cr.state == c.CAL_ABORTED && cr.result == 27 && size(targets, 1) == 2, 'cal_stop at a target');
    expect_error('ysp_eye:arg', @() ysp_eye('cal_key', h, 0));

    % ---- map_time ----
    ysp_eye('record_start', h);
    check(wait_until(@() getfield(ysp_eye('stats', h), 'bracket', 'ready') && ~isempty(ysp_eye('newest', h)), 3), 'bracket fit ready');
    s = ysp_eye('newest', h);
    tm = ysp_eye('map_time', h, s.dev_ns);
    check(~isempty(tm) && abs(tm - s.t) < 0.002, 'map_time');

    % ---- LOST and back ----
    ysp_eye('fake_set', struct('link_down', 1));
    check(wait_until(@() ysp_eye('state', h) == c.LOST, 2), 'LOST');
    check(ysp_eye('record_state', h) == c.RECORD_OFF, 'LOST: recording off');
    expect_error('ysp_eye:state', @() ysp_eye('record_start', h, 0.5));
    ysp_eye('fake_set', struct('link_down', 0));
    check(ysp_eye('wait_running', h, 3), 'back: %s', ysp_eye('error', h));
    check(getfield(ysp_eye('stats', h), 'opens') >= 2, 'reopened');

    % ---- close ----
    ysp_eye('record_start', h);
    ysp_eye('file_open', h, 'S02.edf');
    ysp_eye('close', h);   % stops the recording, closes the file and the link
    expect_error('ysp_eye:handle', @() ysp_eye('state', h));
    fs = ysp_eye('fake_state');
    check(fs.lib_alive == 0 && fs.connected == 0 && fs.recording == 0 && fs.file_open == 0 && fs.overlap == 0, ...
          'close: recording, file, link and the library thread ended');

    % ---- not running, FAILED ----
    ysp_eye('fake_reset', struct('link_down', 1));
    h = open_fake(struct());
    check(~ysp_eye('wait_running', h, 0.3) && ysp_eye('state', h) == c.OPENING, 'not running: OPENING');
    ysp_eye('close', h);
    fs = ysp_eye('fake_state');
    check(fs.open_calls >= 1 && fs.open_calls == fs.closes, 'every failed open closed');
    ysp_eye('fake_reset', struct('wrong_link', 1));
    h = open_fake(struct());
    expect_error('ysp_eye:failed', @() ysp_eye('wait_running', h, 3));
    check(ysp_eye('state', h) == c.FAILED, 'FAILED');
    ysp_eye('close', h);

    % ---- close during OPENING: waits for the connect, then closes its link ----
    ysp_eye('fake_reset', struct('open_block_ms', 600));
    h = open_fake(struct());
    pause(0.1);
    check(ysp_eye('state', h) == c.OPENING, 'OPENING');
    t1 = tic;
    ysp_eye('close', h);
    dt = toc(t1);
    check(dt >= 0.3 && dt <= 3, 'close during OPENING: %.3f s', dt);
    fs = ysp_eye('fake_state');
    check(fs.lib_alive == 0 && fs.connected == 0 && fs.open_calls == 1 && fs.closes == 1, 'close during OPENING');

    % ---- the mouse emulation: no tracker, the gaze from the feed ----
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'mouse', 'mouse', struct('rate', 500))));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'mouse', struct())));
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'mouse', 'mouse', struct('rate_hz', 5000))));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'mouse', 'mouse', struct('ppd', 1e-50))));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'mouse', 'mouse', struct('vel_window', 1e-12))));
    h = ysp_eye('open', struct('backend', 'mouse', 'screen', [1024 768], 'no_elevate', true, ...
                               'mouse', struct('offset_x', 30, 'offset_y', -20, 'clock_offset', -5)));
    check(ysp_eye('wait_running', h, 2), 'mouse: RUNNING: %s', ysp_eye('error', h));
    info = ysp_eye('info', h);
    check(info.backend == c.MOUSE && info.rate_hz == 1000 && info.units == c.UNITS_SCREEN_PX, 'mouse: info');
    check(getfield(ysp_eye('source', h), 'tier') == c.TIER_SIM, 'mouse: tier SIM');
    ysp_eye('mouse_feed', h, 100, 200);
    pause(0.1);
    g = ysp_eye('newest_row', h);
    check(g(2) == 130 && g(3) == 180 && g(4) == 130, 'mouse: the gaze is the feed plus the offset');
    s = ysp_eye('newest', h);
    check(abs(double(s.dev_ns - s.t_ns) + 5e9) < 2e6, 'mouse: the device clock 5 s behind');
    expect_error('ysp_eye:arg', @() ysp_eye('mouse_feed', h, NaN, 1));
    ysp_eye('mouse_feed', h, NaN, NaN, [], 'blink');
    pause(0.1);
    ysp_eye('mouse_feed', h, 100, 200);
    pause(0.05);
    ev = ysp_eye('events', h);
    check(sum([ev.control] == c.EYE_BLINK) == 2, 'mouse: a blink, its start and end');
    % the calibration: look at each target for 150 ms, then accept it
    ysp_eye('cal_start', h, 'calibrate');
    seen = 0; n = 0; t1 = tic;
    cr = ysp_eye('cal_poll', h);
    while cr.state ~= c.CAL_RESULT && cr.state ~= c.CAL_FAILED && toc(t1) < 10
        if cr.visible && cr.target_seq ~= seen
            seen = cr.target_seq; n = n + 1;
            ysp_eye('mouse_feed', h, cr.x, cr.y);
            pause(0.15);
            ysp_eye('cal_accept', h);
        end
        pause(0.002);
        cr = ysp_eye('cal_poll', h);
    end
    check(cr.state == c.CAL_RESULT && cr.result == 0 && cr.err_max < 0.01 && n == 9, 'mouse: calibration %s', cr.message);
    ysp_eye('cal_accept', h);
    check(cal_next(h, c.CAL_RESULT).state == c.CAL_DONE, 'mouse: kept');
    ysp_eye('mouse_feed', h, 300, 300);
    pause(0.05);
    g = ysp_eye('newest_row', h);
    check(g(2) == 300 && g(3) == 300, 'mouse: the offset corrected');
    check(strcmp(ysp_eye('command', h, 'x = 1'), 'ignored by the mouse emulation'), 'mouse: command');
    expect_error('ysp_eye:na', @() ysp_eye('file_open', h, 'S01'));
    ysp_eye('close', h);
    expect_error('ysp_eye:handle', @() ysp_eye('mouse_feed', h, 1, 1));

    % ---- clear closes what is open ----
    % MATLAB, and Octave 7.3 too (measured 2026-12-14), unloads the MEX file
    % at the clear, and the fake's state with it: what the close did can be
    % read only where the file stays loaded (the fake's opens survive). In
    % all of them the old handle is gone and a new open runs.
    ysp_eye('fake_reset');
    h = open_fake(struct());
    check(ysp_eye('wait_running', h, 3), 'RUNNING before the clear');
    ysp_eye('record_start', h);
    clear ysp_eye;   % mexAtExit: every handle closed
    fs = ysp_eye('fake_state');
    if fs.opens > 0
        check(fs.lib_alive == 0 && fs.connected == 0 && fs.recording == 0 && fs.closes == 1, ...
              'clear ysp_eye closes the tracker');
    else
        disp('clear ysp_eye: the MEX file was unloaded, so the close is not visible here');
    end
    expect_error('ysp_eye:handle', @() ysp_eye('state', h));
    ysp_eye('fake_reset');
    h = open_fake(struct());
    check(ysp_eye('wait_running', h, 3), 'a new tracker after the clear');
    ysp_eye('close', h);
    ysp_eye('fake_reset');

    fprintf('PASS (%d checks)\n', YSP_EYE_CHECKS);
end

function h = open_fake(d)
    d.backend = 'eyelink';
    d.fake = true;
    d.screen = [1920 1080];
    d.no_elevate = true;
    d.retry = 0.1;
    h = ysp_eye('open', d);
end

function ok = wait_until(f, timeout)
    t = tic;
    ok = f();
    while ~ok && toc(t) < timeout
        pause(0.005);
        ok = f();
    end
end

function [cr, targets] = cal_run(h, c, what, x, y, accept_all)
    ysp_eye('cal_start', h, what, x, y);
    cr = ysp_eye('cal_poll', h);
    check(any(cr.state == [c.CAL_STARTING c.CAL_SETUP c.CAL_TARGET]), 'cal_start: %s', cr.state_name);
    seen = 0;
    targets = zeros(0, 2);
    t = tic;
    while toc(t) < 3
        cr = ysp_eye('cal_poll', h);
        if any(cr.state == [c.CAL_RESULT c.CAL_DONE c.CAL_FAILED c.CAL_ABORTED])
            return;
        end
        if cr.visible && cr.target_seq ~= seen
            seen = cr.target_seq;
            targets(end + 1, :) = [cr.x cr.y]; %#ok<AGROW>
            if accept_all || size(targets, 1) < 2
                ysp_eye('cal_accept', h);
            else
                ysp_eye('cal_stop', h);
            end
        end
        pause(0.002);
    end
    error('test_mex_eye:fail', 'FAIL: the calibration did not end (%s)', cr.state_name);
end

function cr = cal_next(h, state)
    t = tic;
    cr = ysp_eye('cal_poll', h);
    while cr.state == state && toc(t) < 1
        pause(0.001);
        cr = ysp_eye('cal_poll', h);
    end
end

function check(cond, msg, varargin)
    global YSP_EYE_CHECKS %#ok<GVMIS>
    YSP_EYE_CHECKS = YSP_EYE_CHECKS + 1;
    if ~cond
        error('test_mex_eye:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_EYE_CHECKS %#ok<GVMIS>
    YSP_EYE_CHECKS = YSP_EYE_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_eye:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_eye:fail', 'FAIL: expected %s, nothing was raised', id);
end
