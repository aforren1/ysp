function test_mex()
%TEST_MEX  Key checks of the ysp_stair, ysp_quest, ysp_aep, ysp_trials and
%   ysp_serial MEX functions, and the time units of ysp_parallel (no port
%   needed). Runs in MATLAB and in Octave. Prints PASS, or stops with the
%   error of the first check that failed.
%
%   Build first (run build.m), then from this directory:  test_mex
%
%   ysp_serial needs no port for its argument and handle checks. With the
%   environment variable YSP_TEST_ECHO_PORT set to the port of an echo board
%   (firmware/ysp_echo), it also runs the async reader on a 2000-line stream.
%
%   Every random draw comes from ysp_trials('splitmix'), so both interpreters
%   see the same stream and the same numbers.

    here = fileparts(mfilename('fullpath'));
    addpath(here);
    global YSP_TEST_STATE YSP_TEST_CHECKS %#ok<GVMIS>
    YSP_TEST_STATE = uint64(20260923);
    YSP_TEST_CHECKS = 0;

    fprintf('ysp_stair %s, ysp_quest %s, ysp_aep %s, ysp_trials %s\n', ...
        ysp_stair('version'), ysp_quest('version'), ysp_aep('version'), ysp_trials('version'));

    test_stair();
    test_quest();
    test_aep();
    test_trials();
    test_trials_v02();
    test_trials_jitter();
    test_trials_v06();
    test_trials_enums(here);
    test_serial();
    test_parallel();
    fprintf('PASS (%d checks)\n', YSP_TEST_CHECKS);
end

% ---------------------------------------------------------------------------

function u = urand()
    global YSP_TEST_STATE %#ok<GVMIS>
    [u, YSP_TEST_STATE] = ysp_trials('splitmix', YSP_TEST_STATE);
end

function check(cond, msg, varargin)
    global YSP_TEST_CHECKS %#ok<GVMIS>
    YSP_TEST_CHECKS = YSP_TEST_CHECKS + 1;
    if ~cond
        error('test_mex:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    try
        f();
    catch e
        check(strcmp(e.identifier, id), 'expected error %s, got %s (%s)', id, e.identifier, e.message);
        return;
    end
    error('test_mex:fail', 'FAIL: expected error %s, got none', id);
end

function out = failing_model(varargin) %#ok<STOUT>
    error('user:model', 'model failed');
end

function p = weibull_log(x, a, b, g, l)
    p = g + (1 - g - l) .* (1 - exp(-10 .^ (b .* (x - a))));
end

% ---------------------------------------------------------------------------

function test_stair()
    % A hand-derived 1-up-2-down track: correct, correct steps down; an
    % incorrect steps up and reverses.
    d = struct('start', 10, 'n_down', 2, 'steps', 1, 'stop_trials', 6);
    h = ysp_stair('open', d);
    resp = [1 1 0 1 1 1];
    want = [10 10 9 10 10 9];
    for t = 1:6
        x = ysp_stair('next', h);
        check(x == want(t), 'stair proposal %d: %g, want %g', t, x, want(t));
        ysp_stair('update', h, x, resp(t));
    end
    check(ysp_stair('done', h), 'stair not done after stop_trials');
    check(strcmp(ysp_stair('stop_reason', h), 'trials'), 'stair stop reason');
    check(ysp_stair('n_reversals', h) == 2, 'stair reversal count %d', ysp_stair('n_reversals', h));
    hist = ysp_stair('history', h);
    check(isequal(hist.proposed.', want) && isequal(hist.response.', resp), 'stair history');
    check(isequal(ysp_stair('reversal_trial', h).', [3 5]), 'stair reversal trials');
    check(abs(ysp_stair('estimate', h, 'reversals') - 9.5) < 1e-12, 'stair estimate');
    check(abs(ysp_stair('convergence_p', 1, 2) - sqrt(0.5)) < 1e-12, 'convergence_p');
    check(abs(ysp_stair('weighted_scale', 0.75) - 1/3) < 1e-12, 'weighted_scale');
    expect_error('ysp_stair:arg', @() ysp_stair('update', h, 5, 2));
    ysp_stair('close', h);
    expect_error('ysp_stair:handle', @() ysp_stair('next', h));
    expect_error('ysp_stair:open', @() ysp_stair('open', struct('start', 1, 'steps', 1)));
    expect_error('ysp_stair:arg', @() ysp_stair('open', struct('start', 1, 'steps', 1, 'stop_trial', 3)));
    expect_error('ysp_stair:usage', @() ysp_stair('nosuchcommand'));

    % Enums are names only, in and out (docs/bindings.md, "One way: enums")
    [v, hv] = ysp_stair('version');
    check(strcmp(v, '2.0.0') && ~isempty(regexp(hv, '^0\.3\.', 'once')), 'stair version %s, header %s', v, hv);
    h = ysp_stair('open', struct('start', 10, 'steps', 1, 'stop_trials', 3, 'rule', 'UpDown', 'step_type', 'lin'));
    check(strcmp(ysp_stair('stop_reason', h), 'none'), 'stair stop reason none while running');
    ev = ysp_stair('update', h, ysp_stair('next', h), 1);
    check(iscell(ev) && isequal(ev, {'step'}), 'stair update events: a cell of names');
    ev = ysp_stair('update', h, ysp_stair('next', h), 0);
    check(isequal(ev, {'step', 'reversal'}), 'stair update events: step and reversal');
    ev = ysp_stair('update', h, ysp_stair('next', h), 1);
    check(any(strcmp(ev, 'done')), 'stair update events: done');
    check(ysp_stair('estimate', h, 'LAST') == ysp_stair('next', h), 'stair estimator name in any case');
    expect_error('ysp_stair:arg', @() ysp_stair('estimate', h, 3));
    expect_error('ysp_stair:arg', @() ysp_stair('estimate', h, 'mean'));
    expect_error('ysp_stair:arg', @() ysp_stair('open', struct('start', 1, 'steps', 1, 'stop_trials', 3, 'rule', 1)));
    expect_error('ysp_stair:arg', @() ysp_stair('open', struct('start', 1, 'steps', 1, 'stop_trials', 3, 'step_type', 1)));
    expect_error('ysp_stair:usage', @() ysp_stair('strerror', h));   % gone: no call gives a code
    ysp_stair('close', h);

    % functionSignatures.json (MATLAB's tab completion) names the commands
    % the MEX takes and the estimator names it takes
    txt = fileread(fullfile(fileparts(mfilename('fullpath')), 'functionSignatures.json'));
    jsondecode(txt);
    k0 = strfind(txt, '"ysp_stair": {');
    check(~isempty(k0), 'signatures: a ysp_stair entry');
    ent = stq_sig_entry(txt, k0(1));
    cmds = stq_sig_commands(ent);
    check(numel(cmds) == 19 && numel(unique(cmds)) == numel(cmds), 'signatures: %d ysp_stair commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_stair(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    h = ysp_stair('open', struct('start', 1, 'steps', 1, 'stop_trials', 3));
    msg = '';
    try, ysp_stair('estimate', h, 1); catch e, msg = e.message; end
    check(isequal(stq_sig_choices(ent, 'estimator'), stq_choices(msg(strfind(msg, 'one of'):end))), ...
          'signatures: estimator choices (%s)', msg);
    ysp_stair('close', h);

    % A 1-up-3-down log staircase against a simulated observer converges.
    d = struct('start', 0.5, 'n_down', 3, 'step_type', 'log', 'steps', [0.3 0.15 0.075], ...
               'min', 0.001, 'max', 1, 'stop_reversals', 14);
    h = ysp_stair('open', d);
    while ~ysp_stair('done', h)
        x = ysp_stair('next', h);
        ysp_stair('update', h, x, ysp_stair('simulate_response', weibull_log(log10(x), -1.5, 3.5, 0.5, 0.02), urand()));
    end
    thr = log10(ysp_stair('estimate', h));
    check(abs(thr + 1.45) < 0.3, 'stair 1-up-3-down estimate %.3f far from the 79%% point', thr);
    ysp_stair('close', h);

    % Save after 9 trials, load, and finish: the same as the uninterrupted run.
    resp = [1 1 1 0 1 1 1 1 0 0 1 1 1 0 1 1 1 1 1 0];
    h1 = ysp_stair('open', d);
    h2 = ysp_stair('open', d);
    for t = 1:numel(resp)
        ysp_stair('update', h1, ysp_stair('next', h1), resp(t));
        if t <= 9, ysp_stair('update', h2, ysp_stair('next', h2), resp(t)); end
    end
    b = ysp_stair('save', h2);
    check(isa(b, 'uint8') && isequal(char(b(1:4)), 'YSTR'), 'stair snapshot bytes');
    ysp_stair('close', h2);
    h3 = ysp_stair('load', b, d);
    for t = 10:numel(resp)
        ysp_stair('update', h3, ysp_stair('next', h3), resp(t));
    end
    check(isequal(ysp_stair('save', h3), ysp_stair('save', h1)), 'stair resumed snapshot differs');
    check(ysp_stair('next', h3) == ysp_stair('next', h1), 'stair resumed proposal differs');
    d2 = d;
    d2.stop_reversals = 15;
    expect_error('ysp_stair:load', @() ysp_stair('load', b, d2));
    expect_error('ysp_stair:load', @() ysp_stair('load', b(1:end-1), d));
    ysp_stair('close', h1);
    ysp_stair('close', h3);
    fprintf('ysp_stair: ok\n');
end

function c = stq_choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = stq_sig_entry(txt, k)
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

function cmds = stq_sig_commands(ent)
    % every command an entry names
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, stq_choices(tok{i}{1})]; end %#ok<AGROW>
end

function c = stq_sig_choices(ent, name)
    % the choices of the argument called name
    tok = regexp(ent, ['"name": "' name '",\s*"kind": "[a-z]+",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'], ...
                 'tokens', 'once');
    c = stq_choices(tok{1});
end

% ---------------------------------------------------------------------------

function d = psi_desc()
    d = struct();
    d.stim = {{-3, 0, 31}};
    d.param = {{-3, 0, 61}, {0.5, 6, 12}, 0.5, 0.02};
    d.stop_trials = 100;
end

function test_quest()
    truth = [-1.5 3.5 0.5 0.02];

    % A Psi run recovers its threshold.
    h = ysp_quest('open', psi_desc());
    while ~ysp_quest('done', h)
        [i, x] = ysp_quest('next', h);
        k = ysp_quest('simulate', h, i, truth, urand());
        check(abs(x - ysp_quest('stim_value', h, i)) < 1e-15, 'next second output');
        ysp_quest('update', h, i, k);
    end
    est = ysp_quest('estimate', h, 'mean');
    check(abs(est(1) - truth(1)) < 0.2, 'Psi threshold %.3f, truth %.3f', est(1), truth(1));
    post = ysp_quest('posterior', h);
    check(isequal(size(post), [61 12]), 'posterior shape');
    check(abs(sum(post(:)) - 1) < 1e-9, 'posterior mass');
    m = ysp_quest('marginal', h, 1);
    check(max(abs(m - sum(post, 2))) < 1e-12, 'marginal against the posterior');
    hs = ysp_quest('history', h);
    check(numel(hs.outcome) == 100 && all(hs.stim_index >= 1), 'quest history');
    ysp_quest('close', h);

    % The same model through pf_batch fills the same table.
    d = psi_desc();
    d.stop_trials = 20;
    d2 = d;
    d2.pf_batch = @(s, P) [1 - weibull_log(s(1), P(:,1), P(:,2), P(:,3), P(:,4)), ...
                               weibull_log(s(1), P(:,1), P(:,2), P(:,3), P(:,4))];
    h1 = ysp_quest('open', d);
    h2 = ysp_quest('open', d2);
    for t = 1:20
        i1 = ysp_quest('next', h1);
        i2 = ysp_quest('next', h2);
        check(i1 == i2, 'pf_batch selection differs at trial %d', t);
        k = ysp_quest('simulate', h1, i1, truth, urand());
        ysp_quest('update', h1, i1, k);
        ysp_quest('update', h2, i2, k);
    end
    dp = max(abs(ysp_quest('posterior', h1) - ysp_quest('posterior', h2)));
    check(max(dp(:)) < 1e-6, 'pf_batch posterior differs by %g', max(dp(:)));
    ysp_quest('close', h2);

    % Save between an update and the next selection, resume, and continue:
    % the two sessions agree bit for bit.
    b = ysp_quest('save', h1);
    check(isa(b, 'uint8'), 'save returns uint8');
    h3 = ysp_quest('load', b, d);
    for t = 1:10
        i1 = ysp_quest('next', h1);
        i3 = ysp_quest('next', h3);
        check(i1 == i3, 'resumed selection differs at trial %d', t);
        k = ysp_quest('simulate', h1, i1, truth, urand());
        ysp_quest('update', h1, i1, k);
        ysp_quest('update', h3, i3, k);
    end
    check(isequal(ysp_quest('posterior', h1), ysp_quest('posterior', h3)), 'resumed posterior differs');
    ysp_quest('close', h3);

    % Async: the same responses give the same posterior as the plain loop.
    ha = ysp_quest('open', d);
    hs = ysp_quest('open', d);
    ysp_quest('async_start', ha, struct('queue_depth', 1));
    snap = ysp_quest('async_poll', ha);
    check(snap.seq == 0, 'first snapshot seq');
    for t = 1:8
        is = ysp_quest('next', hs);
        check(snap.proposed == is, 'async proposal differs at trial %d', t);
        k = ysp_quest('simulate', hs, is, truth, urand());
        ysp_quest('update', hs, is, k);
        seq = ysp_quest('async_submit', ha, snap.proposed, k);
        snap = ysp_quest('async_wait', ha, seq, 5);
        check(snap.seq >= seq && snap.n_trials == t, 'async wait');
    end
    expect_error('ysp_quest:busy', @() ysp_quest('next', ha));
    ysp_quest('async_stop', ha);
    check(isequal(ysp_quest('posterior', ha), ysp_quest('posterior', hs)), 'async posterior differs');
    ysp_quest('close', hs);

    % A MATLAB rng refuses the async layer; an integer seed does not.
    d3 = d; d3.rng = @() rand(); d3.subset_size = 8;
    hr = ysp_quest('open', d3);
    expect_error('ysp_quest:arg', @() ysp_quest('async_start', hr));
    ysp_quest('close', hr);
    d3.rng = 7;
    hr = ysp_quest('open', d3);
    ysp_quest('async_start', hr);
    ysp_quest('async_stop', hr);
    ysp_quest('close', hr);

    % Error ids.
    expect_error('ysp_quest:arg', @() ysp_quest('update', ha, 0, 1));
    expect_error('ysp_quest:arg', @() ysp_quest('update', ha, 1, 5));
    d4 = d; d4.pf_batch = @failing_model;
    expect_error('user:model', @() ysp_quest('open', d4));
    d4.pf_batch = @(s, P) ones(3, 3);
    expect_error('ysp_quest:callback', @() ysp_quest('open', d4));
    expect_error('ysp_quest:open', @() ysp_quest('open', rmfield(d, 'stop_trials')));
    expect_error('ysp_quest:load', @() ysp_quest('load', uint8([1 2 3]), d));
    ysp_quest('close', ha);
    ysp_quest('close', h1);
    expect_error('ysp_quest:handle', @() ysp_quest('next', h1));

    % Enums are names only, in and out (docs/bindings.md, "One way: enums")
    [v, hv] = ysp_quest('version');
    check(strcmp(v, '2.0.0') && ~isempty(regexp(hv, '^0\.7\.', 'once')), 'quest version %s, header %s', v, hv);
    dq = psi_desc();
    dq.stop_trials = 5;
    dq.pf = 'Logistic';
    dq.select = 'entropy';
    dq.tiebreak = 'NEAREST';
    hq = ysp_quest('open', dq);
    check(strcmp(ysp_quest('stop_reason', hq), 'none'), 'quest stop reason none while running');
    check(strcmp(ysp_quest('async_policy', hq), 'none'), 'quest policy none before start');
    ysp_quest('async_start', hq, struct('estimator', 'Mode'));
    pol = ysp_quest('async_policy', hq);
    check(any(strcmp(pol, {'normal', 'below_normal'})), 'quest policy while running: %s', pol);
    snap = ysp_quest('async_wait', hq, ysp_quest('async_submit', hq, 1, 1), 5);
    check(strcmp(snap.update_rc, 'ok') && strcmp(snap.stop, 'none'), 'quest snapshot names (%s, %s)', ...
          snap.update_rc, snap.stop);
    ysp_quest('async_stop', hq);
    check(numel(ysp_quest('estimate', hq, 'MEDIAN')) == 4, 'quest estimator name in any case');
    check(strcmp(ysp_quest('strerror', 'full'), 'trial history is full'), 'quest strerror takes a name');
    expect_error('ysp_quest:arg', @() ysp_quest('strerror', -3));
    expect_error('ysp_quest:arg', @() ysp_quest('estimate', hq, 0));
    expect_error('ysp_quest:arg', @() ysp_quest('async_start', hq, struct('estimator', 1)));
    for f = {'pf', 'select', 'tiebreak'}
        db = psi_desc();
        db.(f{1}) = 1;
        expect_error('ysp_quest:arg', @() ysp_quest('open', db));
        db.(f{1}) = 'nosuchname';
        expect_error('ysp_quest:arg', @() ysp_quest('open', db));
    end

    % functionSignatures.json names the commands and the names the MEX takes
    txt = fileread(fullfile(fileparts(mfilename('fullpath')), 'functionSignatures.json'));
    jsondecode(txt);
    k0 = strfind(txt, '"ysp_quest": {');
    check(~isempty(k0), 'signatures: a ysp_quest entry');
    ent = stq_sig_entry(txt, k0(1));
    cmds = stq_sig_commands(ent);
    check(numel(cmds) == 48 && numel(unique(cmds)) == numel(cmds), 'signatures: %d ysp_quest commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_quest(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    msg = '';
    try, ysp_quest('estimate', hq, 1); catch e, msg = e.message; end
    check(isequal(stq_sig_choices(ent, 'estimator'), stq_choices(msg(strfind(msg, 'one of'):end))), ...
          'signatures: estimator choices (%s)', msg);
    msg = '';
    try, ysp_quest('strerror', 1); catch e, msg = e.message; end
    check(isequal(stq_sig_choices(ent, 'code'), stq_choices(msg(strfind(msg, 'one of'):end))), ...
          'signatures: code choices (%s)', msg);
    ysp_quest('close', hq);
    fprintf('ysp_quest: ok\n');
end

% ---------------------------------------------------------------------------

function test_aep()
    % 1-D Bernoulli detection, threshold at -1.5 log units for p = 0.75
    % with guess 0.5: truth p(x) = 0.5 + 0.5 * Phi((x + 1.5) / 0.3).
    ptrue = @(x) 0.5 + 0.5 * 0.5 * erfc(-((x + 1.5) / 0.3) / sqrt(2));
    d = struct('lo', -3, 'hi', 0, 'guess', 0.5, 'target_p', 0.75, 'n_init', 6, ...
               'n_candidates', 61, 'fit', true, 'fit_every', 10, 'stop_trials', 60);
    h = ysp_aep('open', d);
    for t = 1:40
        [x, idx] = ysp_aep('next', h); %#ok<ASGLU>
        ysp_aep('update', h, x, double(urand() < ptrue(x)));
    end
    b = ysp_aep('save', h);
    h2 = ysp_aep('load', b, d);
    while ~ysp_aep('done', h)
        x = ysp_aep('next', h);
        x2 = ysp_aep('next', h2);
        check(isequal(x, x2), 'resumed GP proposal differs');
        y = double(urand() < ptrue(x));
        ysp_aep('update', h, x, y);
        ysp_aep('update', h2, x2, y);
    end
    [thr, lo, hi] = ysp_aep('threshold', h);
    check(abs(thr + 1.5) < 0.35, 'GP threshold %.3f, truth -1.5', thr);
    check(lo <= thr && thr <= hi, 'GP band does not contain the threshold');
    [thr2] = ysp_aep('threshold', h2);
    check(thr == thr2, 'resumed GP threshold differs');
    p = ysp_aep('predict_p_many', h, [-3; -1.5; 0]);
    check(numel(p) == 3 && p(1) < p(3), 'predict_p_many');
    hy = ysp_aep('get_hyper', h);
    check(isfield(hy, 'lengthscale') && hy.lengthscale > 0, 'get_hyper');
    hist = ysp_aep('history', h);
    check(size(hist.x, 1) == 60 && islogical(hist.init), 'GP history');
    expect_error('ysp_aep:arg', @() ysp_aep('update', h, [0 0], 1));
    expect_error('ysp_aep:arg', @() ysp_aep('open', struct('lo', 0, 'hi', 1, 'stop_trials', 5, 'lik', 'nosuch')));
    % one way (MEX 2.0.0): names out, names in, no number form
    r = ysp_aep('stop_reason', h);
    check(ischar(r) && any(strcmp(r, {'trials', 'full'})), 'stop_reason is a name (%s)', r);
    [mv, hv] = ysp_aep('version');
    check(strcmp(mv, '2.0.0') && ischar(hv) && ~isempty(hv), 'version: binding %s, header %s', mv, hv);
    expect_error('ysp_aep:usage', @() ysp_aep('strerror', h));   % gone: the error id is the name
    ysp_aep('close', h);
    ysp_aep('close', h2);
    e1 = struct('lo', 0, 'hi', 1, 'stop_trials', 5, 'target_p', 0.75);
    for f = {'lik', 'kernel', 'link', 'model', 'acq'}
        expect_error('ysp_aep:arg', @() ysp_aep('open', setfield(e1, f{1}, 0))); %#ok<SFLD>
    end
    he = ysp_aep('open', setfield(setfield(e1, 'acq', 'EAVC'), 'kernel', 'rbf')); %#ok<SFLD>
    check(strcmp(ysp_aep('stop_reason', he), 'none'), 'stop_reason none before a stop');
    rc = ysp_aep('update', he, 0.5, 1);
    check(strcmp(rc, 'ok'), 'an update''s code is a name (%s)', rc);
    ysp_aep('close', he);
    e2 = struct('lo', [0 0], 'hi', [2 1], 'intensity_dim', 2, 'stop_trials', 5, 'target_p', 0.75, 'dim_levels', [3 0]);
    hk = ysp_aep('open', setfield(e2, 'dim_kind', {'categorical', 'continuous'})); %#ok<SFLD>
    ysp_aep('close', hk);
    expect_error('ysp_aep:arg', @() ysp_aep('open', setfield(e2, 'dim_kind', {2, 0}))); %#ok<SFLD>
    try, ysp_aep('open', setfield(e1, 'acq', 1)); catch e, msg = e.message; end %#ok<SFLD>
    acq_names = aep_choices(msg(strfind(msg, 'one of'):end));
    check(isequal(acq_names, {'lse', 'eavc', 'localmi', 'balv', 'bald', 'random', 'ucb', 'ei', 'thompson'}), ...
          'acq names (%s)', msg);

    % The fixed values are desc.hyperparams (ysp/aep.h 0.17.0); the old name
    % hyper is an unknown field.
    hd = struct('lo', 0, 'hi', 1, 'stop_trials', 5, 'target_p', 0.75, ...
                'hyperparams', struct('lengthscale', 0.2, 'outputscale', 2), ...
                'hyperparams_max', struct('mean', 3));
    hh = ysp_aep('open', hd);
    hy = ysp_aep('get_hyper', hh);
    check(hy.lengthscale == 0.2 && hy.outputscale == 2, 'desc.hyperparams in force');
    ysp_aep('close', hh);
    expect_error('ysp_aep:arg', @() ysp_aep('open', struct('lo', 0, 'hi', 1, 'stop_trials', 5, 'target_p', 0.75, ...
                 'hyper', struct('lengthscale', 0.2))));

    % Async with fit_in_idle off equals the plain loop.
    d.fit = false; d.stop_trials = 12;
    ha = ysp_aep('open', d);
    hs = ysp_aep('open', d);
    ysp_aep('async_start', ha);
    pol = ysp_aep('async_policy', ha);
    check(any(strcmp(pol, {'normal', 'below_normal'})), 'async_policy is a name of ysp/rt.h''s set (%s)', pol);
    snap = ysp_aep('async_poll', ha);
    check(isfield(snap, 'hyperparams') && ~isfield(snap, 'hyper'), 'the snapshot names hyperparams');
    check(strcmp(snap.stop, 'none') && strcmp(snap.update_rc, 'ok') && ischar(snap.threshold_rc), ...
          'snapshot stop, update_rc and threshold_rc are names');
    for t = 1:10
        xs = ysp_aep('next', hs);
        check(isequal(xs, snap.x), 'GP async proposal differs at trial %d', t);
        y = double(urand() < ptrue(xs));
        ysp_aep('update', hs, xs, y);
        seq = ysp_aep('async_submit', ha, snap.x, y);
        snap = ysp_aep('async_wait', ha, seq, 10);
    end
    ysp_aep('async_stop', ha);
    check(ysp_aep('log_marginal', ha) == ysp_aep('log_marginal', hs), 'GP async posterior differs');
    ysp_aep('close', ha);
    ysp_aep('close', hs);

    % functionSignatures.json (MATLAB's tab completion) names the commands
    % the MEX takes; a desc's enum names are struct fields, which MATLAB
    % does not complete
    txt = fileread(fullfile(fileparts(mfilename('fullpath')), 'functionSignatures.json'));
    jsondecode(txt);
    k0 = strfind(txt, '"ysp_aep": {');
    check(~isempty(k0), 'signatures: a ysp_aep entry');
    ent = aep_sig_entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, aep_choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 48 && numel(unique(cmds)) == numel(cmds), 'signatures: %d ysp_aep commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_aep(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    fprintf('ysp_aep: ok\n');
end

function c = aep_choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = aep_sig_entry(txt, k)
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

% ---------------------------------------------------------------------------

function test_trials()
    % Method of constant stimuli: 2 x 3 factorial, constrained order.
    d = struct('reps', 6, 'order', 'constrained', 'rng', uint64(42));
    d.factors = {{'ori', 2}, {'con', 3}};
    d.constraints = ysp_trials('max_run', 'ori', 'any', 2);
    h = ysp_trials('open', d);
    check(ysp_trials('n_conditions', h) == 6, 'factorial size');
    check(ysp_trials('condition_from_levels', h, [2 3]) == 6, 'condition_from_levels');
    check(isequal(ysp_trials('levels', h, 4), [2 1]), 'levels');
    for t = 1:15
        ti = ysp_trials('next', h);
        ysp_trials('update', h, double(urand() < 0.7));
    end
    % Save mid-session, resume, and finish both.
    b = ysp_trials('save', h);
    d2 = d; d2.rng = ysp_trials('rng_state', h);
    h2 = ysp_trials('load', b, d2);
    while true
        ti = ysp_trials('next', h);
        ti2 = ysp_trials('next', h2);
        check(isequal(ti, ti2), 'resumed trial differs');
        if isempty(ti), break; end
        y = double(urand() < 0.7);
        ysp_trials('update', h, y);
        ysp_trials('update', h2, y);
    end
    H = ysp_trials('history', h);
    check(isequal(H, ysp_trials('history', h2)), 'resumed history differs');
    ori = zeros(numel(H.condition), 1);
    for t = 1:numel(ori), ori(t) = ysp_trials('level', h, H.condition(t), 1); end
    run = 1;
    for t = 2:numel(ori)
        if ori(t) == ori(t-1), run = run + 1; else, run = 1; end
        check(run <= 2, 'max_run broken at trial %d', t);
    end
    check(numel(H.condition) == 36 && all(H.done), 'MOCS trial count');
    hdr = ysp_trials('format_header', h);
    check(ischar(hdr) && hdr(end) == sprintf('\n'), 'format_header');
    expect_error('ysp_trials:order', @() ysp_trials('update', h, 1));
    ysp_trials('close', h);
    ysp_trials('close', h2);

    % Three staircases and a catch condition, never two catch trials in a
    % row; the level of each staircase trial is the 8-byte record.
    stairs = cell(1, 3);
    for k = 1:3
        stairs{k} = ysp_stair('open', struct('start', 0.3, 'n_down', k + 1, 'step_type', 'log', ...
            'steps', [0.2 0.1], 'min', 0.001, 'max', 1, 'stop_reversals', 6));
    end
    d = struct('n_conditions', 1, 'reps', 10, 'order', 'constrained', ...
               'track_rate', 0.9, 'rng', 7, 'record_size', 8);
    d.constraints = ysp_trials('min_gap', 'condition', 1, 1);
    d.tracks = {{'stair', stairs{1}}, {'stair', stairs{2}}, {'stair', stairs{3}}};
    h = ysp_trials('open', d);
    levels = [];
    while true
        ti = ysp_trials('next', h);
        if isempty(ti), break; end
        if ti.track > 0
            s = stairs{ti.track};
            x = ysp_stair('next', s);
            r = ysp_stair('simulate_response', weibull_log(log10(x), -1.5, 3.5, 0.5, 0.02), urand());
            ysp_stair('update', s, x, r);
            ysp_trials('update', h, r, x);
            levels(end+1) = x; %#ok<AGROW>
        else
            ysp_trials('update', h, double(urand() < 0.5));
        end
    end
    check(ysp_trials('done', h), 'trials not done');
    for k = 1:3, check(ysp_stair('done', stairs{k}), 'staircase %d not done', k); end
    H = ysp_trials('history', h);
    catchs = find(H.condition == 1);
    check(numel(catchs) == 10, 'catch trial count %d', numel(catchs));
    check(all(diff(catchs) > 1) || any(H.violation), 'two catch trials in a row');
    tr = find(H.track > 0);
    check(numel(tr) == numel(levels), 'track trial count');
    for j = 1:numel(tr)
        check(typecast(ysp_trials('record', h, tr(j)), 'double') == levels(j), 'record %d', j);
    end
    check(all(ysp_trials('record', h, catchs(1)) == 0), 'a catch trial record is zeroed');
    % A closed staircase handle surfaces as that module's error, from next.
    d.tracks = {{'stair', stairs{1}}};
    d.n_conditions = 1; d.track_rate = 1; d.constraints = [];
    ysp_stair('close', stairs{1});
    h3 = ysp_trials('open', d);
    expect_error('ysp_stair:handle', @() ysp_trials('next', h3));
    ysp_trials('close', h3);
    for k = 2:3, ysp_stair('close', stairs{k}); end
    expect_error('ysp_trials:open', @() ysp_trials('open', struct('n_conditions', 2)));
    expect_error('ysp_trials:arg', @() ysp_trials('open', struct('n_conditions', 2, 'reps', 1, 'nosuch', 1)));
    ysp_trials('close', h);
    fprintf('ysp_trials: ok\n');
end

% ---------------------------------------------------------------------------
% ysp_trials v0.2: tables, names, rules, units, balance, groups, Latin squares.

function test_trials_v02()
    csv = sprintf(['target,contrast,word\n' ...
                   'a,0.25,cat\na,0.5,dog\nb,0.25,"new york"\nb,0.5,ox\ncatch,0,emu\ncatch,0,yak\n']);
    info = ysp_trials('table', csv);
    check(isequal(info.columns, {'target', 'contrast', 'word'}), 'table columns');
    check(isequal(info.types, {'string', 'number', 'string'}), 'table types');
    check(info.n_rows == 6 && strcmp(info.values{3, 3}, 'new york'), 'table values');
    check(isequal(info.levels{1}, {'a', 'b', 'catch'}), 'table levels');
    expect_error('ysp_trials:table', @() ysp_trials('table', struct('csv', sprintf('x,y\n1,a\n"0,5",b\n'), 'types', struct('x', 'number'))));
    % The same design by names and by rules gives one schedule.
    d = struct('table', csv, 'reps', 6, 'order', 'constrained', 'rng', 99, 'block_size', 12);
    d.constraints = [ysp_trials('max_run', 'target', 'any', 2), ...
                     ysp_trials('max_in_window', 'target', 'catch', 2, 1), ...
                     ysp_trials('first_not', 'target', 'catch')];
    h = ysp_trials('open', d);
    r = struct('table', csv, 'rng', 99, 'rules', sprintf(['order constrained\nreps 6\n' ...
               'max_run target 2\nmax_in_window target=catch 2 1\nfirst_not target=catch\nblock_size 12\n']));
    h2 = ysp_trials('open', r);
    check(isequal(ysp_trials('schedule', h), ysp_trials('schedule', h2)), 'rules and names give different schedules');
    r.rules = ysp_trials('format_rules', h2);
    h3 = ysp_trials('open', r);
    check(isequal(ysp_trials('schedule', h3), ysp_trials('schedule', h2)), 'format_rules does not paste back');
    row = ysp_trials('values', h, 3);
    check(strcmp(row.word, 'new york') && row.contrast == 0.25, 'values');
    ysp_trials('close', h); ysp_trials('close', h2); ysp_trials('close', h3);
    expect_error('ysp_trials:rules', @() ysp_trials('open', struct('table', csv, 'rules', 'maxrep target 2')));
    % Units: every prime directly followed by a target.
    u = sprintf('kind\nprime\ntarget\nfill\nfill\n');
    h = ysp_trials('open', struct('table', u, 'reps', 5, 'order', 'constrained', 'rng', 4, ...
                                  'constraints', ysp_trials('followed_by', 'kind', 'prime', 'target')));
    s = ysp_trials('schedule', h);
    for k = 1:numel(s)
        if s(k) == 1, check(k < numel(s) && s(k + 1) == 2, 'a prime not followed by a target'); end
    end
    ysp_trials('close', h);
    % Balance: every ordered pair twice, a flagged lead-in.
    h = ysp_trials('open', struct('table', sprintf('lvl\nA\nB\nC\n'), 'reps', 6, 'order', 'constrained', ...
                                  'rng', 12, 'constraints', ysp_trials('balance', 'lvl')));
    s = ysp_trials('schedule', h);
    check(numel(s) == 19, 'balance length');
    cnt = zeros(3);
    for k = 2:numel(s), cnt(s(k - 1), s(k)) = cnt(s(k - 1), s(k)) + 1; end
    check(all(cnt(:) == 2), 'balance pair counts');
    while ~isempty(ysp_trials('next', h)), ysp_trials('update', h, 1); end
    H = ysp_trials('history', h);
    check(H.leadin(1) && ~any(H.leadin(2:end)), 'lead-in flag');
    ysp_trials('close', h);
    % Groups in Williams order; Latin squares.
    g = sprintf('block,item\nA,1\nA,2\nB,1\nB,2\nC,1\nC,2\nD,1\nD,2\n');
    h = ysp_trials('open', struct('table', g, 'reps', 1, 'order', 'full_random', 'rng', 2, ...
        'groups', struct('factor', 'block', 'mode', 'blocked', 'order', 'balanced_latin', 'participant', 1)));
    s = ysp_trials('schedule', h);
    want = ysp_trials('latin', 4, 1, true);
    blocks = ceil(s / 2);
    check(isequal(blocks(1:2:end).', want), 'groups in Williams order');
    ysp_trials('close', h);
    [w, rows] = ysp_trials('latin', 5, 7, true);
    check(rows == 10 && isequal(sort(w), 1:5), 'latin rows and permutation');
    h = ysp_trials('open', struct('n_conditions', 4, 'order', 'list', 'order_list', [4 1 1 3]));
    check(isequal(ysp_trials('schedule', h).', [4 1 1 3]), 'order list');
    ysp_trials('close', h);
    fprintf('ysp_trials v0.2: ok\n');
end

% ---------------------------------------------------------------------------

function test_trials_jitter()
    % Jitter (v0.2.1): drawn per trial, logged, replayed by a fresh open.
    d = struct('n_conditions', 3, 'reps', 4, 'order', 'full_random', 'rng', 31);
    d.jitters = [ysp_trials('uniform', 'iti', 0.8, 1.2, [60000 1001]), ...
                 ysp_trials('exponential', 'fp', 0.5, 2.0, 0.4), ...
                 ysp_trials('choice', 'soa', [0.1 0.2 0.4])];
    h = ysp_trials('open', d);
    check(isequal(ysp_trials('jitter_names', h), {'iti', 'fp', 'soa'}), 'jitter names');
    k = 0;
    ti = ysp_trials('next', h);
    while ~isempty(ti)
        k = k + 1;
        v = ysp_trials('jitter', h, ti.index, 'iti');
        check(v.frames >= 48 && v.frames <= 71, 'iti frames');
        check(v.ns == int64(round(double(v.frames) * 1001e9 / 60000)), 'iti ns');
        v = ysp_trials('jitter', h, ti.index, 2);
        check(v.s >= 0.5 && v.s <= 2.0 && v.frames == -1, 'fp bounds');
        ysp_trials('update', h, 1);
        ti = ysp_trials('next', h);
    end
    check(k == 12, 'jitter session length');
    hdr = ysp_trials('format_header', h);
    check(~isempty(strfind(hdr, ',iti,fp,soa')), 'jitter columns in the header');
    h2 = ysp_trials('open', d);
    ysp_trials('restore', h2, ones(1, 12));
    for i = 1:12
        check(strcmp(ysp_trials('format_row', h, i), ysp_trials('format_row', h2, i)), 'jitter replay');
    end
    ysp_trials('close', h); ysp_trials('close', h2);
    v = ysp_trials('jitter_map', ysp_trials('uniform', 'x', 0.8, 1.2, [60000 1001]), 0);
    check(v.frames == 48 && v.ns == int64(800800000), 'jitter_map');
    expect_error('ysp_trials:arg', @() ysp_trials('jitter_map', ysp_trials('uniform', 'x', 1.2, 0.8), 0.5));
    expect_error('ysp_trials:open', @() ysp_trials('open', struct('n_conditions', 1, 'reps', 1, ...
        'jitters', ysp_trials('uniform', 'x', 0.801, 0.81, 60))));
    fprintf('ysp_trials v0.2.1 jitter: ok\n');
end

% ---------------------------------------------------------------------------
% trials v0.6: variables, the trial streams, rate 'display', 256 columns.
% The stream is written here from the manual's VARIABLES, apart from the
% header. MATLAB and Octave saturate uint64 arithmetic, so the products and
% sums mod 2^64 go through 16-bit limbs held in doubles (exact below 2^53).

function v = u64_hex(h)
    % 16 hex digits, as two exact 32-bit halves
    v = bitor(bitshift(uint64(hex2dec(h(1:8))), 32), uint64(hex2dec(h(9:16))));
end

function h = hex_u64(v)
    h = sprintf('%08x%08x', double(bitshift(v, -32)), double(bitand(v, uint64(4294967295))));
end

function l = u64_limbs(a)
    l = zeros(1, 4);
    for k = 1:4
        l(k) = double(bitand(bitshift(a, -16 * (k - 1)), uint64(65535)));
    end
end

function z = u64_join(r)
    z = uint64(0);
    for k = 1:4
        z = bitor(z, bitshift(uint64(r(k)), 16 * (k - 1)));
    end
end

function r = u64_carry(r)
    c = 0;
    for k = 1:4
        v = r(k) + c;
        r(k) = mod(v, 65536);
        c = floor(v / 65536);
    end
end

function z = u64_add(a, b)
    z = u64_join(u64_carry(u64_limbs(a) + u64_limbs(b)));
end

function z = u64_mul(a, b)
    la = u64_limbs(a);
    lb = u64_limbs(b);
    r = zeros(1, 4);
    for i = 1:4
        for j = 1:5 - i
            r(i + j - 1) = r(i + j - 1) + la(i) * lb(j);
        end
    end
    z = u64_join(u64_carry(r));
end

function z = mix64(z)
    z = u64_mul(bitxor(z, bitshift(z, -30)), u64_hex('BF58476D1CE4E5B9'));
    z = u64_mul(bitxor(z, bitshift(z, -27)), u64_hex('94D049BB133111EB'));
    z = bitxor(z, bitshift(z, -31));
end

function z = trial_stream(seed, i, k)
    % output(i, k) of the manual, i the 0-based trial index
    g = u64_hex('9E3779B97F4A7C15');
    st = mix64(u64_add(bitxor(uint64(seed), u64_hex('6A09E667F3BCC909')), u64_mul(uint64(i + 1), g)));
    z = mix64(u64_add(st, u64_mul(uint64(k + 1), g)));
end

function q = var_draw(seed, i, j, n)
    % floor((output(i, 1 + j) >> 11) n / 2^53), 0-based, in exact steps
    x = double(bitshift(trial_stream(seed, i, 1 + j), -11));
    xh = floor(x / 2^26);
    xl = x - xh * 2^26;
    q = floor((xh * n + floor(xl * n / 2^26)) / 2^27);
end

function tf = ends_with(s, tail)
    tf = numel(s) >= numel(tail) && strcmp(s(end - numel(tail) + 1:end), tail);
end

function expect_error_msg(id, pat, f)
    try
        f();
    catch e
        check(strcmp(e.identifier, id), 'expected error %s, got %s (%s)', id, e.identifier, e.message);
        check(~isempty(strfind(e.message, pat)), 'error %s: "%s" not in "%s"', id, pat, e.message);
        return;
    end
    error('test_mex:fail', 'FAIL: expected error %s, got none', id);
end

function n = run_out(h)
    n = 0;
    ti = ysp_trials('next', h);
    while ~isempty(ti)
        n = n + 1;
        ysp_trials('update', h, 1);
        ti = ysp_trials('next', h);
    end
end

function test_trials_v06()
    lim = ysp_trials('limits');
    check(lim.max_vars == 4 && lim.max_var_values == 32 && lim.max_columns == 256 && lim.max_trials == 4096, ...
          'limits');

    % the stream as the manual writes it; the pins of tests/adapt/trials_test_vars.h
    check(strcmp(hex_u64(trial_stream(uint64(0), 0, 0)), '96dcb1d7126a6eba'), 'stream pin 1');
    check(strcmp(hex_u64(trial_stream(uint64(20261021), 999, 2)), 'b1f2fa923152ea67'), 'stream pin 2');

    % every value and trial seed against that stream
    seed = intmax('uint64') - 4;                         % 2^64 - 5
    sides = {'left', 'right'};
    odd = {'a b', 'c,d', 'e'};
    d = struct('n_conditions', 3, 'reps', 6, 'order', 'full_random', 'rng', 5, 'seed', seed);
    d.vars = [ysp_trials('var_choice', 'side', sides), ysp_trials('var_choice', 'odd', odd)];
    h = ysp_trials('open', d);
    check(isequal(ysp_trials('var_names', h), {'side', 'odd'}), 'var names');
    n = 0;
    ti = ysp_trials('next', h);
    while ~isempty(ti)
        n = n + 1;
        i0 = ti.index - 1;
        check(strcmp(ysp_trials('var', h, ti.index, 'side'), sides{var_draw(seed, i0, 0, 2) + 1}), 'var side, trial %d', n);
        check(strcmp(ysp_trials('var', h, ti.index, 2), odd{var_draw(seed, i0, 1, 3) + 1}), 'var odd, trial %d', n);
        check(ysp_trials('var_index', h, ti.index, 'odd') == var_draw(seed, i0, 1, 3) + 1, 'var_index, trial %d', n);
        s = ysp_trials('trial_seed', h, ti.index);
        check(isa(s, 'uint64') && s == trial_stream(seed, i0, 0), 'trial_seed, trial %d', n);
        ysp_trials('update', h, 1);
        ti = ysp_trials('next', h);
    end
    check(n == 18, 'v0.6 session length %d', n);
    expect_error('ysp_trials:arg', @() ysp_trials('var', h, 19, 1));
    expect_error_msg('ysp_trials:arg', 'no variable of that name', @() ysp_trials('var', h, 1, 'nope'));
    expect_error('ysp_trials:arg', @() ysp_trials('var_index', h, 1, 3));
    expect_error('ysp_trials:arg', @() ysp_trials('trial_seed', h, 0));
    % variables draw nothing from the session's generator: the same schedule
    u = ysp_trials('open', struct('n_conditions', 3, 'reps', 6, 'order', 'full_random', 'rng', 5));
    run_out(u);
    hu = ysp_trials('history', u);
    hh = ysp_trials('history', h);
    check(isequal(hu.condition, hh.condition), 'vars move no draw of the schedule');
    check(isempty(strfind(ysp_trials('format_header', u), 'trial_seed')), 'no trial_seed column without a seed');
    check(isempty(ysp_trials('var_names', u)), 'no var names');
    ysp_trials('close', u);
    ysp_trials('close', h);

    % the data line, replay by restore, a snapshot and its refusal
    d = struct('n_conditions', 2, 'reps', 5, 'order', 'random', 'rng', 3, 'seed', 9);
    d.vars = [ysp_trials('var_choice', 'side', {'left', 'right'}), ysp_trials('var_choice', 'w', {'x,y', 'z'})];
    h = ysp_trials('open', d);
    run_out(h);
    check(ends_with(ysp_trials('format_header', h), sprintf(',outcome,side,w,trial_seed\n')), 'v0.6 header');
    for i = 1:10
        w = ysp_trials('var', h, i, 'w');
        if strcmp(w, 'x,y'), w = '"x,y"'; end
        want = sprintf(',%s,%s,x%s\n', ysp_trials('var', h, i, 'side'), w, hex_u64(ysp_trials('trial_seed', h, i)));
        check(ends_with(ysp_trials('format_row', h, i), want), 'v0.6 row %d', i);
    end
    r = ysp_trials('open', d);
    hist = ysp_trials('history', h);
    ysp_trials('restore', r, hist.outcome);
    for i = 1:10
        check(strcmp(ysp_trials('format_row', r, i), ysp_trials('format_row', h, i)), 'v0.6 replay row %d', i);
    end
    ysp_trials('close', r);
    % a snapshot in the middle: format 5, the same values after load
    p = ysp_trials('open', d);
    for i = 1:4
        ysp_trials('next', p);
        ysp_trials('update', p, 1);
    end
    snap = ysp_trials('save', p);
    check(snap(5) == 5, 'snapshot format 5');
    q = ysp_trials('load', snap, d);
    for i = 1:4
        check(strcmp(ysp_trials('var', q, i, 'w'), ysp_trials('var', p, i, 'w')) && ...
              ysp_trials('trial_seed', q, i) == ysp_trials('trial_seed', p, i), 'loaded var, trial %d', i);
    end
    run_out(p);
    run_out(q);
    for i = 1:10
        check(strcmp(ysp_trials('format_row', q, i), ysp_trials('format_row', h, i)), 'loaded session row %d', i);
    end
    d2 = d;
    d2.seed = 10;
    expect_error_msg('ysp_trials:load', 'desc.seed does not match', @() ysp_trials('load', snap, d2));
    ysp_trials('close', p); ysp_trials('close', q); ysp_trials('close', h);

    % a seed without variables still logs trial seeds
    h = ysp_trials('open', struct('n_conditions', 2, 'reps', 2, 'rng', 1, 'seed', 77));
    run_out(h);
    check(ends_with(ysp_trials('format_header', h), sprintf(',outcome,trial_seed\n')), 'seed-only header');
    check(ends_with(ysp_trials('format_row', h, 3), sprintf(',x%s\n', hex_u64(trial_stream(uint64(77), 2, 0)))), ...
          'seed-only row');
    ysp_trials('close', h);

    % the trial_seed column reads back as text, all 64 bits
    top0 = false;
    seeds = {uint64(0), uint64(1), bitshift(uint64(1), 63), intmax('uint64')};
    for m = 1:numel(seeds)
        d = struct('n_conditions', 2, 'reps', 8, 'order', 'random', 'rng', 7, 'seed', seeds{m});
        d.vars = ysp_trials('var_choice', 'side', {'left', 'right'});
        h = ysp_trials('open', d);
        run_out(h);
        txt = ysp_trials('format_header', h);
        for i = 1:16, txt = [txt ysp_trials('format_row', h, i)]; end %#ok<AGROW>
        tb = ysp_trials('table', txt);
        c = find(strcmp(tb.columns, 'trial_seed'));
        check(numel(c) == 1 && strcmp(tb.types{c}, 'string'), 'trial_seed is a string column');
        for i = 1:16
            v = tb.values{i, c};
            s = ysp_trials('trial_seed', h, i);
            check(numel(v) == 17 && v(1) == 'x' && u64_hex(v(2:end)) == s, 'trial_seed round trip');
            top0 = top0 || bitshift(s, -60) == 0;
        end
        ysp_trials('close', h);
    end
    check(top0, 'a seed with a leading zero digit was seen');

    % the var statement, its round trip through format_rules, and errors
    rules = sprintf('order random\nreps 3\nvar side choice left right\nvar q choice "a b" c\n');
    d = struct('n_conditions', 2, 'rng', 4, 'seed', 11, 'rules', rules);
    h = ysp_trials('open', d);
    check(isequal(ysp_trials('var_names', h), {'side', 'q'}), 'rules vars');
    fr = ysp_trials('format_rules', h);
    check(~isempty(strfind(fr, sprintf('\nvar side choice left right\nvar q choice "a b" c\n'))), 'format_rules var');
    run_out(h);
    d.rules = fr;
    g = ysp_trials('open', d);
    run_out(g);
    for i = 1:6
        check(strcmp(ysp_trials('var', g, i, 'q'), ysp_trials('var', h, i, 'q')), 'rules round trip %d', i);
    end
    ysp_trials('close', g); ysp_trials('close', h);
    expect_error_msg('ysp_trials:rules', 'expected: var NAME choice', @() ysp_trials('open', ...
        struct('n_conditions', 2, 'rng', 4, 'rules', sprintf('reps 1\nvar side left right\n'))));
    expect_error_msg('ysp_trials:open', 'needs 1 to 32 values', @() ysp_trials('open', ...
        struct('n_conditions', 2, 'reps', 1, 'rng', 4, 'vars', ysp_trials('var_choice', 'side', {}))));
    v5 = ysp_trials('var_choice', 'a', {'x'});
    expect_error('ysp_trials:arg', @() ysp_trials('open', struct('n_conditions', 1, 'reps', 1, 'vars', [v5 v5 v5 v5 v5])));
    expect_error('ysp_trials:arg', @() ysp_trials('var_choice', 'side', 'left'));
    expect_error('ysp_trials:arg', @() ysp_trials('open', struct('n_conditions', 1, 'reps', 1, ...
        'vars', struct('name', 'side', 'values', {{'left', 2}}))));
    expect_error('ysp_trials:arg', @() ysp_trials('open', struct('n_conditions', 1, 'reps', 1, 'seed', -1)));
    % non-ASCII text in and out: Octave's char arrays hold UTF-8 bytes,
    % MATLAB's UTF-16 code units; the header holds UTF-8 either way
    if exist('OCTAVE_VERSION', 'builtin')
        ete = char([195 169 116 195 169]);   % U+00E9 t U+00E9
        snow = char([226 152 131]);          % U+2603, outside Latin-1
    else
        ete = char([233 116 233]);
        snow = char(9731);
    end
    h = ysp_trials('open', struct('n_conditions', 1, 'reps', 6, 'rng', 1, 'seed', 3, ...
        'vars', ysp_trials('var_choice', 'v', {ete, snow})));
    run_out(h);
    got = arrayfun(@(i) ysp_trials('var', h, i, 'v'), 1:6, 'UniformOutput', false);
    check(all(strcmp(got, ete) | strcmp(got, snow)) && any(strcmp(got, ete)) && any(strcmp(got, snow)), ...
          'non-ASCII values round trip');
    k = find(strcmp(got, snow), 1);
    check(~isempty(strfind(ysp_trials('format_row', h, k), [',' snow ','])), 'non-ASCII value in the data line');
    ysp_trials('close', h);
    csv = sprintf('w,n\n%s,1\n%s,2\n', ete, snow);
    tb = ysp_trials('table', csv);
    check(strcmp(tb.levels{1}{1}, ete) && strcmp(tb.values{2, 1}, snow), 'non-ASCII table levels');
    h = ysp_trials('open', struct('table', csv, 'reps', 1, 'rng', 1, ...
        'rules', sprintf('order constrained\nfirst_not w=%s\n', ete)));
    check(ysp_trials('condition_at', h, 1) == 2 && ends_with(ysp_trials('format_rules', h), ['first_not w=' ete char(10)]), ...
          'non-ASCII level in rules text');
    ysp_trials('close', h);
    h = ysp_trials('open', struct('table', csv, 'reps', 1, 'rng', 1, 'order', 'constrained', ...
        'constraints', ysp_trials('first_not', 'w', snow)));
    check(ysp_trials('condition_at', h, 1) == 1, 'non-ASCII level in a constraint');
    ysp_trials('close', h);
    expect_error_msg('ysp_trials:arg', ['''' snow 'x'''], @() ysp_trials('open', struct('table', csv, ...
        'reps', 1, 'rng', 1, 'order', 'constrained', 'constraints', ysp_trials('first_not', 'w', [snow 'x']))));

    % rate 'display': the same draws as the same fixed rate
    kw = struct('n_conditions', 2, 'reps', 10, 'order', 'random', 'rng', 6);
    d = kw;
    d.jitters = ysp_trials('uniform', 'soa_s', 0.8, 1.2, 'display');
    expect_error_msg('ysp_trials:open', 'snaps to the display''s rate', @() ysp_trials('open', d));
    d.display_rate = [60000 1001];
    hd = ysp_trials('open', d);
    f = kw;
    f.jitters = ysp_trials('uniform', 'soa_s', 0.8, 1.2, [60000 1001]);
    hf = ysp_trials('open', f);
    run_out(hd);
    run_out(hf);
    for i = 1:20
        check(isequal(ysp_trials('jitter', hd, i, 1), ysp_trials('jitter', hf, i, 1)), 'rate display draw %d', i);
    end
    check(~isempty(strfind(ysp_trials('format_rules', hd), 'jitter soa_s uniform 0.8 1.2 rate=display')), ...
          'format_rules keeps rate=display');
    check(~isempty(strfind(ysp_trials('format_meta', hd), ' display_rate=60000/1001')), 'format_meta display_rate');
    ysp_trials('close', hd); ysp_trials('close', hf);
    h = ysp_trials('open', struct('n_conditions', 2, 'rng', 6, 'display_rate', 60, 'rules', ...
        sprintf('order random\nreps 10\njitter soa_s uniform 0.8 1.2 rate=display\n')));
    ti = ysp_trials('next', h);
    v = ysp_trials('jitter', h, ti.index, 1);
    check(v.frames >= 48 && v.frames <= 72 && v.ns == int64(round(double(v.frames) * 1e9 / 60)), 'rules rate=display');
    ysp_trials('close', h);
    d.jitters = ysp_trials('uniform', 'soa_s', 0.8, 1.2, 'screen');
    expect_error_msg('ysp_trials:arg', 'display', @() ysp_trials('open', d));
    d.jitters = ysp_trials('uniform', 'soa_s', 0.8, 1.2);
    d.display_rate = 59.94;
    expect_error('ysp_trials:arg', @() ysp_trials('open', d));
    d.display_rate = [0 1];
    expect_error('ysp_trials:arg', @() ysp_trials('open', d));
    expect_error_msg('ysp_trials:arg', 'YTR_RATE_DISPLAY needs a session', ...
        @() ysp_trials('jitter_map', ysp_trials('uniform', 'soa_s', 0.8, 1.2, 'display'), 0.5));

    % 256 columns (table.h 0.3.0); 257 refused
    nc = 256;
    names = cell(1, nc + 1);
    for k = 1:nc + 1, names{k} = sprintf('c%d', k); end
    nl = sprintf('\n');
    csv = [strjoin(names(1:nc), ',') nl strjoin(repmat({'1'}, 1, nc), ',') nl strjoin(repmat({'2'}, 1, nc), ',') nl];
    tb = ysp_trials('table', csv);
    check(numel(tb.columns) == nc && tb.n_rows == 2, '256-column table');
    h = ysp_trials('open', struct('table', csv, 'reps', 1, 'rng', 1));
    check(ysp_trials('n_factors', h) == nc && ysp_trials('n_conditions', h) == 2, '256 factors');
    ti = ysp_trials('next', h);
    check(numel(ti.levels) == nc && isfield(ysp_trials('values', h, ti.condition), 'c256'), '256 levels');
    ysp_trials('update', h, 1);
    hdr = ysp_trials('format_header', h);
    row1 = ysp_trials('format_row', h, 1);
    check(ends_with(hdr, [',c255,c256' nl]) && sum(hdr == ',') == sum(row1 == ','), '256-column data line');
    ysp_trials('close', h);
    csv = [strjoin(names, ',') nl strjoin(repmat({'1'}, 1, nc + 1), ',') nl];
    expect_error('ysp_trials:table', @() ysp_trials('table', csv));
    fprintf('ysp_trials v0.6: ok\n');
end

% ---------------------------------------------------------------------------
% ysp_trials 2.0.0: enums as names only, in and out (docs/bindings.md, "One
% way: enums"), and functionSignatures.json against the function.

function test_trials_enums(here)
    [v, vh] = ysp_trials('version');
    check(strcmp(v, '2.0.0') && ischar(vh) && ~isempty(vh), 'ysp_trials version %s (%s)', v, vh);
    base = struct('n_conditions', 2, 'reps', 1, 'rng', 1);
    % a name in any case is the value; a number is refused, with the names
    d = base; d.order = 'FULL_Random';
    h = ysp_trials('open', d);
    check(isequal(sort(ysp_trials('schedule', h)).', [1 2]), 'order by name');
    ysp_trials('close', h);
    d.order = 1;
    expect_error_msg('ysp_trials:arg', '''sequential'', ''random'', ''full_random'', ''constrained'', ''list'', ''with_replacement''', ...
                     @() ysp_trials('open', d));
    d.order = 'shuffled';
    expect_error_msg('ysp_trials:arg', 'unknown name ''shuffled''', @() ysp_trials('open', d));
    d = base; d.interleave = 0;
    expect_error_msg('ysp_trials:arg', '''random'', ''round_robin''', @() ysp_trials('open', d));
    g = sprintf('block,item\nA,1\nA,2\nB,1\nB,2\n');
    d = struct('table', g, 'reps', 1, 'rng', 1, 'groups', struct('factor', 'block', 'mode', 2));
    expect_error_msg('ysp_trials:arg', '''none'', ''blocked'', ''alternate''', @() ysp_trials('open', d));
    d.groups = struct('factor', 'block', 'mode', 'alternate', 'order', 3);
    expect_error_msg('ysp_trials:arg', '''sequential'', ''random'', ''latin'', ''balanced_latin'', ''list''', @() ysp_trials('open', d));
    d.groups = struct('factor', 'block', 'mode', 'alternate');
    h = ysp_trials('open', d);
    check(isequal(ceil(ysp_trials('schedule', h).' / 2), [1 2 1 2]), 'groups mode alternate by name');
    ysp_trials('close', h);
    expect_error_msg('ysp_trials:arg', '''auto'', ''integer'', ''number'', ''string''', ...
                     @() ysp_trials('table', struct('csv', sprintf('x\n1\n'), 'types', struct('x', 1))));
    info = ysp_trials('table', struct('csv', sprintf('x,y\n1,a\n'), 'types', struct('x', 'STRING', 'y', 'auto')));
    check(isequal(info.types, {'string', 'string'}), 'table types by name');
    % results are names
    c = ysp_trials('max_run', 'condition', 'any', 2);
    check(strcmp(c.rule, 'max_run'), 'a constraint''s rule is its name');
    b = ysp_trials('balance', 'x');
    k = ysp_trials('chunk', 'x');
    check(strcmp(b.rule, 'balance') && strcmp(k.rule, 'chunk'), 'rule names');
    j = ysp_trials('exponential', 'fp', 0.5, 2.0, 0.4);
    jc = ysp_trials('choice', 'c', [0.1 0.2]);
    check(strcmp(j.dist, 'exponential') && strcmp(jc.dist, 'choice'), 'a jitter''s dist is its name');
    c.rule = 0;
    expect_error_msg('ysp_trials:arg', '''max_run'', ''max_in_window''', @() ysp_trials('open', ...
        struct('n_conditions', 2, 'reps', 2, 'order', 'constrained', 'rng', 1, 'constraints', c)));
    j.dist = 2;
    expect_error_msg('ysp_trials:arg', '''uniform'', ''choice'', ''exponential''', @() ysp_trials('jitter_map', j, 0.5));
    % the history's flags are its logical columns; no numeric flags column
    h = ysp_trials('open', base);
    ysp_trials('next', h); ysp_trials('update', h, 1);
    H = ysp_trials('history', h);
    check(~isfield(H, 'flags') && islogical(H.practice) && islogical(H.leadin) && H.done(1), 'history flags as logicals');
    expect_error_msg('ysp_trials:usage', 'unknown command ''strerror''', @() ysp_trials('strerror', h));
    ysp_trials('close', h);

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_trials": {');
    check(~isempty(k0), 'signatures: a ysp_trials entry');
    ent = trials_sig_entry(txt, k0(1));
    pat = '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"';
    tok = regexp(ent, pat, 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, trials_sig_choices(tok{i}{1})]; end %#ok<AGROW>
    tok = regexp(ent, [pat '\s*\]\s*\},\s*\{\s*"name": "h"'], 'tokens');
    hcmds = {};
    for i = 1:numel(tok), hcmds = [hcmds, trials_sig_choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 59 && numel(unique(cmds)) == numel(cmds) && numel(hcmds) == 38, ...
          'signatures: %d commands, %d on a handle', numel(cmds), numel(hcmds));
    % a module command is known without a handle; a handle command reaches
    % the dispatch on a live handle ('close' last)
    for i = 1:numel(cmds)
        if any(strcmp(cmds{i}, hcmds)), continue; end
        msg = '';
        try, ysp_trials(cmds{i}); catch e, msg = e.message; end
        check(isempty(strfind(msg, 'needs a handle')), 'signatures: %s is a module command (%s)', cmds{i}, msg); %#ok<STREMP>
    end
    msg = '';
    try, ysp_trials('nosuch'); catch e, msg = e.message; end
    check(~isempty(strfind(msg, 'needs a handle')), 'signatures: the control for module commands'); %#ok<STREMP>
    h = ysp_trials('open', base);
    hcmds = [setdiff(hcmds, {'close'}), {'close'}];
    for i = 1:numel(hcmds)
        msg = '';
        try, ysp_trials(hcmds{i}, h); catch e, msg = e.message; end
        check(isempty(strfind(msg, 'unknown command')), 'signatures: %s is a handle command (%s)', hcmds{i}, msg); %#ok<STREMP>
    end
    h = ysp_trials('open', base);
    msg = '';
    try, ysp_trials('nosuch', h); catch e, msg = e.message; end
    check(~isempty(strfind(msg, 'unknown command')), 'signatures: the control for handle commands'); %#ok<STREMP>
    ysp_trials('close', h);
    % the balance options are the ones the function takes
    opt = regexp(ent, '"name": "option",\s*"kind": "ordered",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens', 'once');
    msg = '';
    try, ysp_trials('balance', 'x', 'bad'); catch e, msg = e.message; end
    check(isequal(trials_sig_choices(opt{1}), trials_sig_choices(msg)), 'signatures: balance options (%s)', msg);
    fprintf('ysp_trials enums and signatures: ok\n');
end

function c = trials_sig_choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = trials_sig_entry(txt, k)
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

% ---------------------------------------------------------------------------

function test_serial()
    [v, hv] = ysp_serial('version');
    check(strcmp(v, '2.2.0') && ischar(hv) && ~isempty(hv), 'ysp_serial version');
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
    expect_error('ysp_serial:arg', @() ysp_serial('open', 'COM250', struct('write_timeout_ms', 100)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', 'COM250', struct('write_timeout', NaN)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', 'COM250', struct('write_timeout', -1)));
    expect_error('ysp_serial:arg', @() ysp_serial('open', 'COM250', struct('rt_runtime', Inf)));
    % A handle that was never opened: every async call refuses.
    bad = uint64(2^40);
    expect_error('ysp_serial:handle', @() ysp_serial('async_start', bad));
    expect_error('ysp_serial:handle', @() ysp_serial('async_read', bad));
    expect_error('ysp_serial:handle', @() ysp_serial('async_stop', bad));
    expect_error('ysp_serial:usage', @() ysp_serial('async_read'));
    port = getenv('YSP_TEST_ECHO_PORT');
    if isempty(port)
        fprintf('ysp_serial %s: no port (set YSP_TEST_ECHO_PORT for the async stream check): ok\n', v);
        return;
    end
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

% ---------------------------------------------------------------------------

function test_parallel()
    % Times are seconds. No port is needed: the times in the open struct are
    % checked before the open, and without a port the open fails with
    % ysp_parallel:open. With a port, the pulse widths are checked too.
    if exist('ysp_parallel', 'file') ~= 3
        fprintf('ysp_parallel: not built on this platform, skipped\n');
        return;
    end
    t0 = ysp_parallel('now');
    pause(0.05);
    t1 = ysp_parallel('now');
    check(t1 - t0 > 0.04 && t1 - t0 < 1, 'ysp_parallel(''now'') is not in seconds: %g', t1 - t0);
    expect_error('ysp_parallel:usage', @() ysp_parallel('now_us'));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('runtime', -1e-3)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('deadline', Inf)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('period', NaN)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('period', 1e10)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('runtime_ns', 5e5)));
    try
        h = ysp_parallel('open', struct('runtime', 5e-4, 'deadline', 2e-3, 'period', 2e-3));
    catch e
        check(strcmp(e.identifier, 'ysp_parallel:open'), ...
            'expected ysp_parallel:open without a port, got %s (%s)', e.identifier, e.message);
        fprintf('ysp_parallel seconds: ok (no port)\n');
        return;
    end
    closer = onCleanup(@() ysp_parallel('close', h));   %#ok<NASGU>
    s = ysp_parallel('sched', h);
    check(s.runtime > 0 && s.runtime <= s.deadline && s.deadline <= s.period && s.period < 1, ...
        'sched is not in seconds: %g %g %g', s.runtime, s.deadline, s.period);
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulse', h, 0, -1e-3));
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulse', h, 0, Inf));
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulseasync', h, 0, NaN));
    ysp_parallel('pulse', h, 0, 1e-4);
    fprintf('ysp_parallel seconds: ok (port open)\n');
end
