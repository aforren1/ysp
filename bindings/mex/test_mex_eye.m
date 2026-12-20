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
    % 'constants' holds only the numbers of the numeric arrays (2.0.0), one
    % struct per set, named as ysp.eye's classes
    c = ysp_eye('constants');
    check(c.Kind.EYE == 6 && c.EyeControl.FIXATION == 1 && c.EyeControl.SACCADE == 2 && c.EventFlag.DEVTICKS == 16 && ...
          c.SampleFlag.LEFT == 1 && c.SampleFlag.RIGHT == 2 && c.EventType.PRESS == 1 && c.Eye.BOTH == 2 && ...
          c.Tier.SIM == 4 && c.EventMods.ONLINE == 1, 'constants');
    check(isequal(sort(fieldnames(c))', sort({'Eye', 'SampleFlag', 'Kind', 'EventType', 'EventFlag', 'EyeControl', ...
          'EventMods', 'Tier'})), 'constants: the array sets only');
    t0 = ysp_eye('now');
    check(t0 > 0 && abs(ysp_eye('now') - t0) < 1, 'now');

    % ---- arguments ----
    ysp_eye('fake_reset');
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'tobii')));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'device', 0)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'stream', 1000)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'pupil_neon', 'fake', true)));
    % an enum is its name only (2.0.0): no number, no second name
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 1, 'fake', true)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'neon')));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'clock', 0)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'msg_offset', 'texts')));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'probe', -1)));
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'eyelink', 'colour', 1)));
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'pupil_neon')));   % no address
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'serial', 'SN-1')));   % EyeLink reports no serial (1.1.0)
    % ysp/eye.h 0.9.0: a field the backend does not read
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'pupil_core', 'dummy', true)));
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'mouse', 'port', 8080)));
    expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'eyelink', 'fake', true, 'port', 8080)));

    % ---- open, RUNNING, info ----
    h = open_fake(struct('clock', 'SDK', 'msg_offset', 'Text'));   % names in any case
    check(ysp_eye('wait_running', h, 3), 'RUNNING: %s', ysp_eye('error', h));
    check(strcmp(ysp_eye('state', h), 'running'), 'state');
    info = ysp_eye('info', h);
    check(strcmp(info.units, 'screen_px') && info.calibration && info.fake && strcmp(info.backend, 'eyelink'), 'info');
    check(~isfield(info, 'backend_name') && isempty(info.eyes), 'info: no *_name; eyes empty until the recording');
    check(ischar(info.serial) && isempty(info.serial), 'info.serial (1.1.0): libeyelink_core reports none');
    check(numel(info.lib) >= 4 && strcmp(info.lib(end-3:end), 'fake'), 'info.lib: %s', info.lib);
    src = ysp_eye('source', h);
    check(strcmp(src.tier, 'unknown') && strcmp(src.kind, 'eye') && islogical(src.partial), 'source');
    expect_error('ysp_eye:open', @() open_fake(struct()));   % one EyeLink connection
    expect_error('ysp_eye:busy', @() ysp_eye('fake_reset'));   % a tracker is open on the fake
    check(ysp_eye('wait_running', h, Inf), 'wait_running with Inf');
    expect_error('ysp_eye:arg', @() ysp_eye('wait_running', h, -1));
    expect_error('ysp_eye:arg', @() ysp_eye('wait', h, NaN));

    % ---- newest and the stream ----
    check(isempty(ysp_eye('newest_row', h)) && isempty(ysp_eye('newest', h)), 'no samples before the recording');
    ysp_eye('record_start', h);
    check(strcmp(ysp_eye('record_state', h), 'on'), 'record_state: %s', ysp_eye('record_state', h));
    check(wait_until(@() ~isempty(ysp_eye('newest_row', h)), 3), 'a sample');
    pause(0.5);
    g = ysp_eye('newest_row', h);
    check(numel(g) == 14, 'newest_row: 14 values');
    % the fake's gaze encodes its own time: a torn copy shows
    check(g(4) == g(2) + 1 && g(5) == g(3) + 2, 'newest_row: right = left + (1, 2)');
    check(bitand(g(13), c.SampleFlag.LEFT) > 0 && bitand(g(13), c.SampleFlag.RIGHT) > 0, 'flags: both eyes');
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
    check(stats.probe_backoffs == 0, 'stats: probe_backoffs (3.1.0)');
    check(strcmp(stats.state, 'running') && strcmp(stats.record, 'off') && strcmp(stats.last_result, 'ok') && ...
          ~isfield(stats, 'state_name') && ~isfield(stats, 'record_name'), 'stats: names');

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
    while toc(t1) < 3 && ~(any([ev.type] == c.EventType.PRESS & [ev.control] == c.EyeControl.FIXATION) && ...
                           any([ev.type] == c.EventType.RELEASE & [ev.control] == c.EyeControl.FIXATION) && ...
                           any([ev.type] == c.EventType.RELEASE & [ev.control] == c.EyeControl.SACCADE))
        ev = [ev, ysp_eye('wait', h, 0.2)]; %#ok<AGROW>
    end
    ysp_eye('record_stop', h);
    check(~isempty(ev), 'events');
    names = fieldnames(ev);
    check(isequal(names', {'t', 't_ns', 'device', 'control', 'code', 'mods', 'kind', 'type', 'flags', 'stamp', ...
                           'unc', 'x', 'y', 'value', 'aux', 'ticks'}), 'event field order');
    check(all([ev.kind] == c.Kind.EYE) && all([ev.device] == 1) && all(bitand([ev.flags], c.EventFlag.DEVTICKS) > 0), ...
          'event fields');
    check(any([ev.control] == c.EyeControl.FIXATION & [ev.type] == c.EventType.PRESS) && ...
          any([ev.control] == c.EyeControl.FIXATION & [ev.type] == c.EventType.RELEASE), 'fixation start and end');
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
    check(wait_until(@() strcmp(getfield(ysp_eye('stats', h), 'last_result'), 'ok'), 2), 'queued command done');
    check(strcmp(ysp_eye('eyelink_read', h, 'sample_rate'), '1000'), 'eyelink_read');
    check(strcmp(ysp_eye('eyelink_read', h, 'screen_pixel_coords'), '0.000000,0.000000,1919.000000,1079.000000'), 'read coords');
    expect_error('ysp_eye:tracker', @() ysp_eye('eyelink_read', h, 'no_such_variable'));
    expect_error('ysp_eye:arg', @() ysp_eye('eyelink_read', h, 'a b'));
    check(getfield(ysp_eye('stats', h), 'eyelink_mode') == 1, 'eyelink_mode');
    expect_error('ysp_eye:na', @() ysp_eye('pupil_core_notify', h, 'ysp.x'));   % Pupil Core only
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
    expect_error('ysp_eye:arg', @() ysp_eye('cal_start', h, 1));   % a name only (2.0.0)
    cr = ysp_eye('cal_poll', h);
    check(strcmp(cr.state, 'idle') && isempty(cr.what) && ~isfield(cr, 'state_name'), 'cal_poll before cal_start');
    [cr, targets] = cal_run(h, 'calibrate', 0, 0, true);
    check(strcmp(cr.state, 'result') && strcmp(cr.what, 'calibrate') && cr.result == 0, 'calibrate: RESULT');
    check(size(targets, 1) == 5 && any(targets(:, 1) == 960 & targets(:, 2) == 540), 'calibrate: 5 targets');
    fs = ysp_eye('fake_state');
    check(fs.accepts == 5 && fs.cal_applied == 0, 'calibrate: nothing applied before the keep');
    ysp_eye('cal_accept', h);   % keep: Enter at the result screen
    check(strcmp(cal_next(h, 'result').state, 'done') && getfield(ysp_eye('fake_state'), 'cal_applied') == 1, 'keep');
    [cr, targets] = cal_run(h, 'validate', 0, 0, true);
    check(strcmp(cr.state, 'result') && size(targets, 1) == 5 && abs(cr.err_mean - 0.35) < 1e-6 && ...
          abs(cr.err_max - 0.81) < 1e-6 && ~isempty(strfind(cr.message, 'GOOD')), 'validate: RESULT'); %#ok<STREMP>
    ysp_eye('cal_stop', h);   % discard: Escape
    check(strcmp(cal_next(h, 'result').state, 'aborted') && getfield(ysp_eye('fake_state'), 'cal_discards') == 1, 'discard');
    [cr, targets] = cal_run(h, 'Drift', 960, 540, true);
    check(strcmp(cr.state, 'result') && isequal(targets, [960 540]) && abs(cr.err_mean - 0.11) < 1e-6, 'drift');
    ysp_eye('cal_accept', h);
    check(strcmp(cal_next(h, 'result').state, 'done') && getfield(ysp_eye('fake_state'), 'applies') == 1, 'drift: applied');
    [cr, targets] = cal_run(h, 'CALIBRATE', 0, 0, false);
    check(strcmp(cr.state, 'aborted') && cr.result == 27 && size(targets, 1) == 2, 'cal_stop at a target');
    expect_error('ysp_eye:arg', @() ysp_eye('cal_key', h, 0));

    % ---- map_time ----
    ysp_eye('record_start', h);
    check(wait_until(@() getfield(ysp_eye('stats', h), 'bracket', 'ready') && ~isempty(ysp_eye('newest', h)), 3), 'bracket fit ready');
    s = ysp_eye('newest', h);
    tm = ysp_eye('map_time', h, s.dev_ns);
    check(~isempty(tm) && abs(tm - s.t) < 0.002, 'map_time');

    % ---- LOST and back ----
    ysp_eye('fake_set', struct('link_down', 1));
    check(wait_until(@() strcmp(ysp_eye('state', h), 'lost'), 2), 'LOST');
    check(strcmp(ysp_eye('record_state', h), 'off'), 'LOST: recording off');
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
    check(~ysp_eye('wait_running', h, 0.3) && strcmp(ysp_eye('state', h), 'opening'), 'not running: OPENING');
    ysp_eye('close', h);
    fs = ysp_eye('fake_state');
    check(fs.open_calls >= 1 && fs.open_calls == fs.closes, 'every failed open closed');
    ysp_eye('fake_reset', struct('wrong_link', 1));
    h = open_fake(struct());
    expect_error('ysp_eye:failed', @() ysp_eye('wait_running', h, 3));
    check(strcmp(ysp_eye('state', h), 'failed'), 'FAILED');
    ysp_eye('close', h);

    % ---- eyelink_restore (3.0.0): read at the first connect, written back at the close ----
    ysp_eye('fake_reset');
    h = open_fake(struct('eyelink_restore', {{'screen_pixel_coords', 'sample_rate', 'no_such_variable'}}));
    check(ysp_eye('wait_running', h, 3), 'restore: RUNNING');
    [vals, names] = ysp_eye('eyelink_saved', h);
    check(isequal(names, {'screen_pixel_coords', 'sample_rate', 'no_such_variable'}), 'saved: names');
    check(strcmp(vals{1}, '0.000000,0.000000,1023.000000,767.000000') && strcmp(vals{2}, '1000') && isempty(vals{3}), ...
          'saved: the values before the open''s command');
    ysp_eye('command', h, 'sample_rate = 500');
    check(strcmp(ysp_eye('eyelink_read', h, 'sample_rate'), '500'), 'restore: changed');
    ysp_eye('close', h);
    h = open_fake(struct());
    check(ysp_eye('wait_running', h, 3), 'restore: RUNNING again');
    check(strcmp(ysp_eye('eyelink_read', h, 'sample_rate'), '1000'), 'restore: written back at the close');
    check(isempty(ysp_eye('eyelink_saved', h)), 'saved: none without restore');
    ysp_eye('close', h);
    expect_error('ysp_eye:arg', @() open_fake(struct('eyelink_restore', 'sample_rate')));
    expect_error('ysp_eye:arg', @() open_fake(struct('eyelink_restore', {{1}})));
    expect_error('ysp_eye:open', @() open_fake(struct('eyelink_restore', {{'a b'}})));
    % ---- commands (2.4.0): sent at each connect, a refusal counted ----
    h = open_fake(struct('commands', {{'calibration_type = HV5', 'bad thing'}}));
    check(ysp_eye('wait_running', h, 3), 'commands: RUNNING');
    check(getfield(ysp_eye('stats', h), 'commands_failed') == 1, 'commands: one refused');
    ysp_eye('close', h);
    expect_error('ysp_eye:arg', @() open_fake(struct('commands', {{sprintf('a\nb')}})));
    expect_error('ysp_eye:open', @() open_fake(struct('commands', {{sprintf('a\tb')}})));

    % ---- close during OPENING: waits for the connect, then closes its link ----
    ysp_eye('fake_reset', struct('open_block_ms', 600));
    h = open_fake(struct());
    pause(0.1);
    check(strcmp(ysp_eye('state', h), 'opening'), 'OPENING');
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
    check(strcmp(info.backend, 'mouse') && info.rate_hz == 1000 && strcmp(info.units, 'screen_px') && ...
          strcmp(info.eyes, 'both') && strcmp(info.pupil_unit, 'mm'), 'mouse: info');
    check(strcmp(getfield(ysp_eye('source', h), 'tier'), 'sim'), 'mouse: tier SIM');
    expect_error('ysp_eye:arg', @() ysp_eye('mouse_feed', h, 1, 1, [], 'blinks'));
    expect_error('ysp_eye:arg', @() ysp_eye('mouse_feed', h, 1, 1, [], 1));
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
    check(sum([ev.control] == c.EyeControl.BLINK) == 2, 'mouse: a blink, its start and end');
    % the calibration: look at each target for 150 ms, then accept it; each
    % target's onset to 'cal_shown' (2.3.0), false for one not shown
    check(~ysp_eye('cal_shown', h, 1, ysp_eye('now')), 'cal_shown: no procedure');
    expect_error('ysp_eye:arg', @() ysp_eye('cal_shown', h, 0, ysp_eye('now')));
    expect_error('ysp_eye:arg', @() ysp_eye('cal_shown', h, 1, -1));
    ysp_eye('cal_start', h, 'calibrate');
    seen = 0; n = 0; nshown = 0; t1 = tic;
    cr = ysp_eye('cal_poll', h);
    while ~any(strcmp(cr.state, {'result', 'failed'})) && toc(t1) < 10
        if cr.visible && cr.target_seq ~= seen
            seen = cr.target_seq; n = n + 1;
            check(~ysp_eye('cal_shown', h, seen + 1, ysp_eye('now')), 'cal_shown: a target not up yet');
            nshown = nshown + ysp_eye('cal_shown', h, seen, ysp_eye('now'));
            ysp_eye('mouse_feed', h, cr.x, cr.y);
            pause(0.15);
            ysp_eye('cal_accept', h);
        end
        pause(0.002);
        cr = ysp_eye('cal_poll', h);
    end
    check(strcmp(cr.state, 'result') && cr.result == 0 && cr.err_max < 0.01 && n == 9, 'mouse: calibration %s', cr.message);
    check(nshown == 9, 'cal_shown: %d of 9 onsets taken', nshown);
    ysp_eye('cal_accept', h);
    check(strcmp(cal_next(h, 'result').state, 'done'), 'mouse: kept');
    ysp_eye('mouse_feed', h, 300, 300);
    pause(0.05);
    g = ysp_eye('newest_row', h);
    check(g(2) == 300 && g(3) == 300, 'mouse: the offset corrected');
    check(strcmp(ysp_eye('command', h, 'x = 1'), 'ignored by the mouse emulation'), 'mouse: command');
    ysp_eye('pupil_core_notify', h, 'ysp.x');   % 2.4.0: logged, ignored
    ysp_eye('pupil_core_notify', h, 'ysp.x', uint8([129 161 110 1]));
    ysp_eye('pupil_core_notify', h, 'ysp.x', [], 0.5);
    expect_error('ysp_eye:arg', @() ysp_eye('pupil_core_notify', h, 'a b'));
    expect_error('ysp_eye:arg', @() ysp_eye('pupil_core_notify', h, 'ysp.x', uint8([145 1])));   % not a map
    expect_error('ysp_eye:arg', @() ysp_eye('pupil_core_notify', h, 'ysp.x', 'text'));
    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    % the ysp_eye entry only: the file holds every MEX function's
    txt = entry(txt, strfind(txt, '"ysp_eye"'));
    tok = regexp(txt, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    % 44 since 2.4.0: eyelink_read, eyelink_saved, pupil_core_notify (named so
    % since 3.0.0); 41 since 2.3.0: cal_shown; 40 since 2.2.0: cam_feed,
    % cam_stats, cam_lost (test_mex_eye_webcam.m)
    check(numel(cmds) == 44 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_eye(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    % the choices are the table's names: the MEX's own refusal lists them
    what = regexp(txt, '"name": "what",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens', 'once');
    try, ysp_eye('cal_start', h, 'x'); catch e, msg = e.message; end
    check(isequal(choices(what{1}), choices(msg(strfind(msg, 'one of'):end))), 'signatures: cal_start choices (%s)', msg);
    st = regexp(txt, '"name": "state",\s*"kind": "ordered",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens', 'once');
    try, ysp_eye('mouse_feed', h, 1, 1, [], 'x'); catch e, msg = e.message; end
    check(isequal(choices(st{1}), choices(msg)), ...
          'signatures: mouse_feed choices (%s)', msg);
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
    d.backend = 'EyeLink';
    d.fake = true;
    d.screen = [1920 1080];
    d.no_elevate = true;
    d.retry = 0.1;
    h = ysp_eye('open', d);
end

function c = choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z_]+)''', 'tokens'), 'UniformOutput', false);
end

function ok = wait_until(f, timeout)
    t = tic;
    ok = f();
    while ~ok && toc(t) < timeout
        pause(0.005);
        ok = f();
    end
end

function [cr, targets] = cal_run(h, what, x, y, accept_all)
    ysp_eye('cal_start', h, what, x, y);
    cr = ysp_eye('cal_poll', h);
    check(any(strcmp(cr.state, {'starting', 'setup', 'target'})), 'cal_start: %s', cr.state);
    seen = 0;
    targets = zeros(0, 2);
    t = tic;
    while toc(t) < 3
        cr = ysp_eye('cal_poll', h);
        if any(strcmp(cr.state, {'result', 'done', 'failed', 'aborted'}))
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
    error('test_mex_eye:fail', 'FAIL: the calibration did not end (%s)', cr.state);
end

function cr = cal_next(h, state)
    t = tic;
    cr = ysp_eye('cal_poll', h);
    while strcmp(cr.state, state) && toc(t) < 1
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
