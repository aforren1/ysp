function test_mex_response()
%TEST_MEX_RESPONSE  Key checks of the ysp_response MEX function. Runs in
%   MATLAB and in Octave. Prints PASS with the number of checks, or stops
%   with the error of the first check that failed. Build first (run
%   build.m), then from this directory: test_mex_response.
%   tests/adapt/response_test.c checks the header's rules themselves; here
%   each rule is checked once through the binding, with its units. An enum
%   is a name in and out; an event's fields and the data row stay numbers,
%   named by 'constants' (docs/bindings.md, "One way: enums").

    global YSP_RESPONSE_CHECKS %#ok<GVMIS>
    YSP_RESPONSE_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [v, vin] = ysp_response('version');
    fprintf('ysp_response %s (ysp/response.h %s)\n', v, vin);
    K = ysp_response('constants');
    check(K.Kind.BOX == 5 && K.EventType.PRESS == 1 && K.EventFlag.REPEAT == 1 && K.Tier.T1 == 1, 'constants: the event sets');
    check(K.OnsetSource.FLIP == 1 && K.ResultFlag.SENT_MISMATCH == 1024 && K.UNC_MAX_US == 65535 && ...
          K.AXIS_GAMEPAD == 32 && K.MAX_CHOICES == 32, 'constants: the data row sets, axis bases, sizes');
    check(~isfield(K, 'ENDED') && ~isfield(K, 'KIND_BOX') && ~isfield(K, 'Status') && ~isfield(K, 'EntryFlag') && ...
          ~isfield(K, 'EYE_GAZE') && ~isfield(K, 'Mode'), 'constants: only the sets of numeric arrays');
    check(ysp_response('scancode', 'F') == 9 && isempty(ysp_response('scancode', 'nokey')), 'scancode');
    check(strcmp(ysp_response('key_name', 80), 'left'), 'key_name');

    % an event: defaults, key names, units
    ev = ysp_response('event', struct('t', 12.3456789014, 'control', 'f', 'unc', 0.0004));
    check(ev.t_ns == int64(12345678901) && isa(ev.t_ns, 'int64') && ev.control == 9 && ev.type == K.EventType.PRESS && ...
          ev.kind == K.Kind.KEYBOARD, 'event fields');
    ev = ysp_response('event', struct('t', 1, 'type', K.EventType.PRESS, 'control', 'f', 'unc', 1));
    check(ev.value == 1 && ev.unc == 0.065535, 'event value and unc');
    names = {'t', 't_ns', 'device', 'control', 'code', 'mods', 'kind', 'type', 'flags', 'stamp', 'unc', 'x', 'y', ...
             'value', 'aux', 'ticks'};
    check(isequal(fieldnames(ev)', names), 'event field order');

    % a keyboard trial: RT from the onset, classes, release
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.1));
    ysp_response('arm', h, 10.0);
    check(strcmp(ysp_response('key', h, 10.2, 'f'), 'open'), 'early press');
    ysp_response('key', h, 10.25, 'f', false);
    st = ysp_response('set_onset', h, 10.5, struct('src', 'Flip', 'tier', 't1', 'residual', -2e-5, 'frame', 31));
    check(strcmp(st, 'open'), 'onset');
    ysp_response('key', h, 10.55, 'j');
    ysp_response('key', h, 10.555, 'j', 0);
    check(strcmp(ysp_response('key', h, 10.9, 'j'), 'ended'), 'response ends the window');
    ysp_response('key', h, 10.97, 'j', false);
    [r, row] = ysp_response('finish', h);
    check(strcmp(r.response, 'j') && r.choice == 2 && abs(r.rt - 0.4) < 1e-12 && r.rt_ns == int64(400000000), 'rt and response');
    check(r.rt_key_duration_ns == int64(70000000) && r.t_onset_ns == int64(10500000000), 'hold duration, onset ns');
    check(strcmp(r.onset_src, 'flip') && strcmp(r.onset_tier, 't1') && abs(r.onset_residual + 2e-5) < 1e-15 && ...
          r.onset_frame == 31, 'onset fields');
    check(r.n_early == 1 && r.n_anticipations == 1 && r.n_entries == 3 && isequal(r.flags, {'responded'}), 'counts, flags');
    check(strcmp(r.kind, 'keyboard') && strcmp(r.stamp_tier, 'unknown'), 'kind and tier are names');
    check(isequal(fieldnames(row)', {'response', 'rt_s', 'rt_key_duration_s', 'onset_src', 'onset_tier', ...
          'onset_residual_s', 'landing_residual_s', 'onset_frame', 'rsp_tier', 'rsp_flags', 'n_anticipations', 'n_early'}), 'data row columns');
    check(strcmp(row.response, 'j') && abs(row.rt_s - 0.4) < 1e-12 && isnan(row.landing_residual_s) && row.rsp_tier == 0, 'data row values');
    check(row.onset_src == K.OnsetSource.FLIP && row.onset_tier == K.Tier.T1 && row.rsp_flags == K.ResultFlag.RESPONDED, ...
          'the data row is numbers');
    e = ysp_response('entries', h);
    check(numel(e) == 3 && e(3).choice == 2 && any(strcmp(e(1).flags, 'early')) && any(strcmp(e(2).flags, 'anticipation')), 'entries');
    check(isequal(e(3).flags, {'valid', 'released', 'ended'}) && isequal(e(3).arrival_class, {'valid'}) && ...
          strcmp(e(3).kind, 'keyboard') && strcmp(e(3).stamp, 'unknown'), 'an entry''s flags, kind, stamp as names');
    check(e(3).t_release_ns == int64(10970000000) && isequaln(ysp_response('data_row', h), row), 'entry release, data_row');

    % timeout, no deadline
    ysp_response('arm', h, 1.0);
    ysp_response('set_onset', h, 1.0);
    check(strcmp(ysp_response('update', h, 2.4999), 'open') && strcmp(ysp_response('update', h, 2.5), 'ended'), 'deadline');
    r = ysp_response('finish', h);
    check(any(strcmp(r.flags, 'timeout')) && isnan(r.rt) && r.rt_ns == intmin('int64') && r.choice == 0 && isempty(r.response), 'timeout');
    ysp_response('close', h);
    h = ysp_response('open', struct('choices', {{'f'}}, 'duration', Inf));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('update', h, 1e5), 'open'), 'Inf is no deadline');
    ysp_response('close', h);

    % plan, then a final onset a frame late
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.1));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 1.0, struct('final', false, 'src', 'plan', 'residual', 0.001, 'frame', 60));
    check(ysp_response('plan_frame', h) == 60, 'plan frame');
    check(strcmp(ysp_response('key', h, 1.11, 'f'), 'ended'), 'valid against the plan');
    ysp_response('set_onset', h, 1.0167, struct('src', 'flip', 'tier', 't1', 'frame', 60));
    check(isempty(ysp_response('plan_frame', h)), 'final onset');
    r = ysp_response('finish', h);
    check(any(strcmp(r.flags, 'ended_early')) && isnan(r.rt) && abs(r.plan_residual - 0.001) < 1e-15, 'ended early');
    ysp_response('close', h);

    % a response box, a source, the event struct array of one frame
    sb = struct('name', {'left', 'right'}, 'kind', {'box', 'box'}, 'control', {1, 2}, 'device', {2, 2});
    src = struct('kind', 'box', 'tier', 't1', 'partial', true, 'lo', -2e-4, 'hi', 2e-4, 'note', 'loopback');
    h = ysp_response('open', struct('choices', sb, 'duration', 2, 'sources', src));
    ysp_response('arm', h, 20);
    ysp_response('set_onset', h, 20.25);
    evs = struct('t', {20.4, 20.6123, 20.7}, 'kind', K.Kind.BOX, 'type', {K.EventType.PRESS, K.EventType.PRESS, ...
                 K.EventType.RELEASE}, 'control', {2, 2, 2}, 'device', {3, 2, 2});
    check(strcmp(ysp_response('feed', h, evs), 'ended'), 'feed a struct array');
    r = ysp_response('finish', h);
    check(strcmp(r.response, 'right') && abs(r.rt - 0.3623) < 1e-12 && strcmp(r.stamp_tier, 't1') && r.stamp_partial && ...
          strcmp(r.kind, 'box'), 'box response');
    check(abs(r.stamp_lo + 2e-4) < 1e-15 && abs(r.rt_key_duration - 0.0877) < 1e-12, 'source bounds, release');
    check(strcmp(ysp_response('feed', h, struct('t', {})), 'ended'), 'empty feed gives the status');
    ysp_response('close', h);

    % ALL mode: the keyboard only; 'all' takes every kind but SYNC
    h = ysp_response('open', struct());
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('feed', h, struct('t', 0.2, 'kind', K.Kind.MOUSE, 'type', 1, 'control', 1)), 'open'), 'a click is no key');
    check(strcmp(ysp_response('key', h, 0.3, 'q'), 'ended'), 'any key');
    ysp_response('close', h);
    h = ysp_response('open', struct('kinds', 'all'));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('feed', h, struct('t', 0.1, 'kind', K.Kind.SYNC, 'type', 1, 'control', 1)), 'open'), 'sync is not a response');
    check(strcmp(ysp_response('feed', h, struct('t', 0.2, 'kind', K.Kind.PEN, 'type', 1, 'control', 1)), 'ended'), 'all: a pen');
    ysp_response('close', h);
    h = ysp_response('open', struct('kinds', {{'sync'}}));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('feed', h, struct('t', 0.1, 'kind', K.Kind.SYNC, 'type', 1, 'control', 1)), 'ended'), 'wait for the scanner');
    ysp_response('close', h);
    h = ysp_response('open', struct('kinds', {{'mouse', 'BOX'}}));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('key', h, 0.1, 'f'), 'open'), 'kinds: no keyboard');
    check(strcmp(ysp_response('feed', h, struct('t', 0.2, 'kind', K.Kind.BOX, 'type', 1, 'control', 1)), 'ended'), 'kinds: a box');
    ysp_response('close', h);
    % the caller's kinds 9 to 15: 'user+1' to 'user+7' in a choice, a set of
    % kinds and a source; a result's kind is the name, an event's a number
    h = ysp_response('open', struct('choices', struct('name', 'u', 'kind', 'user+4', 'control', 1), ...
                                    'kinds', {{'box', 'USER+4'}}, 'sources', struct('kind', 'user+4', 'tier', 't2')));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    check(strcmp(ysp_response('feed', h, struct('t', 0.1, 'kind', K.Kind.USER + 5, 'type', 1, 'control', 1)), 'open'), ...
          'user+5 is not user+4');
    check(strcmp(ysp_response('feed', h, struct('t', 0.2, 'kind', K.Kind.USER + 4, 'type', 1, 'control', 1)), 'ended'), ...
          'a user+4 choice');
    r = ysp_response('finish', h);
    check(strcmp(r.response, 'u') && strcmp(r.kind, 'user+4'), 'result kind ''user+4'' (%s)', r.kind);
    ysp_response('close', h);
    for bad = {'user+0', 'user+8', 'user4'}
        expect_error('ysp_response:arg', @() ysp_response('open', struct('kinds', {bad})));
        expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', struct('kind', bad{1}, 'control', 1))));
    end

    % a crossing and the trace
    g = struct('name', 'trigger', 'kind', 'gamepad', 'cross', 'rising', 'control', K.AXIS_GAMEPAD + 5, 'level', 0.5, 'hysteresis', 0.2);
    h = ysp_response('open', struct('choices', g, 'trace_cap', 2, 'trace_kinds', {{'gamepad'}}));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    s = struct('t', {0.1, 0.25, 0.3}, 'kind', K.Kind.GAMEPAD, 'type', K.EventType.SAMPLE, 'control', K.AXIS_GAMEPAD + 5, ...
               'value', {0.3, 0.6, 0.7});
    check(strcmp(ysp_response('feed', h, s), 'ended'), 'crossing');
    r = ysp_response('finish', h);
    tr = ysp_response('trace', h);
    check(r.rt_ns == int64(250000000) && numel(tr) == 2 && any(strcmp(r.flags, 'trace_full')) && abs(tr(2).value - 0.6) < 1e-7, 'trace');
    check(tr(1).kind == K.Kind.GAMEPAD && tr(1).type == K.EventType.SAMPLE, 'the trace''s events are numbers');
    ysp_response('close', h);

    % codes sent at the presses
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.1));
    ysp_response('arm', h, 0);
    ysp_response('set_onset', h, 0);
    ysp_response('key', h, 0.4, 'j');
    ysp_response('set_sent', h, struct('t', 0.4, 'kind', 'keyboard', 'device', 0, 'control', 'j', 'choice', 2, 'written', true));
    r = ysp_response('finish', h);
    check(~any(strcmp(r.flags, 'sent_mismatch')) && r.n_sent == 1, 'codes agree');
    ysp_response('set_sent', h, struct('t', 0.4, 'kind', 'keyboard', 'device', 0, 'control', 'j', 'choice', 1, 'written', true));
    r = ysp_response('finish', h);
    check(any(strcmp(r.flags, 'sent_mismatch')), 'another choice''s code');
    expect_error('ysp_response:arg', @() ysp_response('set_sent', h, struct('t', 0.4, 'kind', 0, 'control', 'j')));

    % offline: score a logged stream; the same as the live loop
    lg = struct('t', {0.5, 0.6, 1.05, 1.62, 1.70, 1.75}, 'type', {1, 2, 1, 1, 2, 2}, ...
                'control', {'f', 'f', 'j', 'f', 'f', 'j'});
    ysp_response('close', h);
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.1));
    ysp_response('feed', h, lg(1:2));
    ysp_response('arm', h, 0.9);
    ysp_response('set_onset', h, 1.0);
    ysp_response('feed', h, lg(3:end));
    a = ysp_response('finish', h);
    ysp_response('close', h);
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.1));
    [b, brow] = ysp_response('score', h, lg, 1.0, struct('arm', 0.9));
    check(isequaln(a, b) && strcmp(b.response, 'f') && b.rt_ns == int64(620000000) && b.n_anticipations == 1, 'score is the live loop');
    check(strcmp(brow.response, 'f'), 'score gives the row');
    ysp_response('close', h);
    h = ysp_response('open', struct('choices', {{'f', 'j'}}, 'duration', 1.5, 'min_rt', 0.03));
    b = ysp_response('score', h, lg, 1.0, struct('arm', 0.9));
    check(strcmp(b.response, 'j') && b.rt_ns == int64(50000000), 'rescore with other rules');
    ysp_response('close', h);

    % seconds keep their ns at a day of uptime
    h = ysp_response('open', struct('choices', {{'f'}}));
    ysp_response('arm', h, 86400);
    ysp_response('set_onset', h, 86400.000000001);
    ysp_response('key', h, 86400.4000000004, 'f');
    r = ysp_response('finish', h);
    check(r.t_onset_ns == int64(86400000000001) && r.t_response_ns == int64(86400400000000), 'ns at a day');

    % errors carry their id
    expect_error('ysp_response:arg', @() ysp_response('arm', h, -1));
    % v0.8: a negative min_rt, one window's own bounds, TIMEOUT from the deadline only
    g = ysp_response('open', struct('choices', {{'f', 'j'}}, 'min_rt', -0.3));
    ysp_response('arm', g, 0);
    ysp_response('set_onset', g, 0.5);
    check(strcmp(ysp_response('key', g, 0.3, 'j'), 'ended'), 'a press before the onset is a response');
    r8 = ysp_response('finish', g);
    check(r8.rt_ns == int64(-200000000) && abs(r8.rt + 0.2) < 1e-12, 'negative rt');
    ysp_response('arm', g, 1);
    check(strcmp(ysp_response('set_window', g, -0.1, 0.5), 'open'), 'set_window');
    ysp_response('set_onset', g, 1);
    check(strcmp(ysp_response('update', g, 1.5), 'ended'), 'the window''s deadline');
    r8 = ysp_response('finish', g);
    check(any(strcmp(r8.flags, 'timeout')), 'timeout');
    ysp_response('arm', g, 2);
    ysp_response('set_onset', g, 2);
    check(strcmp(ysp_response('update', g, 1e5), 'open'), 'the next arm has the desc''s window');
    r8 = ysp_response('finish', g);
    check(~any(strcmp(r8.flags, 'timeout')), 'no deadline ran: no timeout');
    expect_error('ysp_response:arg', @() ysp_response('set_window', g, 0.5, 0.5));
    ysp_response('close', g);
    expect_error('ysp_response:arg', @() ysp_response('set_onset', h, NaN));
    expect_error('ysp_response:arg', @() ysp_response('key', h, 1, 'nokey'));
    expect_error('ysp_response:arg', @() ysp_response('feed', h, struct('t', 1, 'type', 0)));
    expect_error('ysp_response:arg', @() ysp_response('feed', h, struct('kind', 0)));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', {{'nokey'}})));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', 'fj')));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', struct('controll', 4))));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choises', {{'f'}})));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('min_rt', 2, 'duration', 1)));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('max_hold', Inf)));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('kinds', {{'nope'}})));
    % names only: a number for an enum is refused, and so is a name in an event's numeric field
    expect_error('ysp_response:arg', @() ysp_response('open', struct('mode', 2)));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('kinds', 1)));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', struct('kind', 5, 'control', 1))));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('choices', struct('key', 'a', 'match', 1))));
    expect_error('ysp_response:arg', @() ysp_response('open', struct('sources', struct('tier', 1))));
    expect_error('ysp_response:arg', @() ysp_response('set_onset', h, 1, struct('src', 1)));
    expect_error('ysp_response:arg', @() ysp_response('set_onset', h, 1, struct('tier', 1)));
    expect_error('ysp_response:arg', @() ysp_response('feed', h, struct('t', 1, 'kind', 'mouse', 'type', 1)));
    % the refusals list the table's names
    msg = err_msg(@() ysp_response('set_onset', h, 1, struct('src', 'nope')));
    check(isequal(choices(msg(strfind(msg, 'one of'):end)), {'other', 'flip', 'audio', 'plan'}), 'src names (%s)', msg);
    msg = err_msg(@() ysp_response('open', struct('mode', 'nope')));
    check(isequal(choices(msg(strfind(msg, 'one of'):end)), {'all', 'list', 'none'}), 'mode names (%s)', msg);
    msg = err_msg(@() ysp_response('open', struct('kinds', 'nope')));
    check(isequal(choices(msg(strfind(msg, 'one of'):end)), ...
                  {'keyboard', 'mouse', 'touch', 'pen', 'gamepad', 'box', 'eye', 'sync', 'user', 'all'}), 'kinds names (%s)', msg);
    ysp_response('close', h);
    expect_error('ysp_response:handle', @() ysp_response('finish', h));
    expect_error('ysp_response:usage', @() ysp_response('nocommand', ysp_response('open')));

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_response": {');
    check(~isempty(k0), 'signatures: a ysp_response entry');
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 21 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        msg = err_msg(@() ysp_response(cmds{i}));
        check(isempty(strfind(msg, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
    end

    fprintf('PASS (%d checks)\n', YSP_RESPONSE_CHECKS);
end

function msg = err_msg(f)
    % the message of the error f raises; '' when it raises none
    msg = '';
    try
        f();
    catch e
        msg = e.message;
    end
end

function c = choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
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

function check(cond, msg, varargin)
    global YSP_RESPONSE_CHECKS %#ok<GVMIS>
    YSP_RESPONSE_CHECKS = YSP_RESPONSE_CHECKS + 1;
    if ~cond
        error('test_mex_response:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_RESPONSE_CHECKS %#ok<GVMIS>
    YSP_RESPONSE_CHECKS = YSP_RESPONSE_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_response:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_response:fail', 'FAIL: expected %s, nothing was raised', id);
end
