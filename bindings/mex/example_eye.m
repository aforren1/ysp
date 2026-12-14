% example_eye.m - ysp_eye MEX demo (MATLAB / Octave)
%
% Build first:   run build.m   (produces ysp_eye)
%   example_eye()                    % the fake libeyelink_core, no tracker
%   example_eye('100.1.1.1')         % a real EyeLink Host PC
%
% Calibrate, record three trials with marks, read the gaze each frame,
% drain the samples and events, and receive the EDF file. The frame loop
% here is a pause; in an experiment it is the display's flip. Every time is
% seconds on ysp_eye('now'). An enum is its name, in and out ('eyelink',
% 'calibrate', c.state 'result').

function example_eye(address)
    real = nargin > 0;
    d = struct('backend', 'eyelink', 'screen', [1920 1080]);
    if real
        d.address = address;
    else
        d.fake = true;
        d.no_elevate = true;
    end
    h = ysp_eye('open', d);
    cleanup = onCleanup(@() close_quietly(h));
    if ~ysp_eye('wait_running', h, 10), error('tracker: %s', ysp_eye('error', h)); end
    info = ysp_eye('info', h);
    fprintf('%s, %s\n', info.model, info.lib);

    % Calibration: the caller draws the target and polls; the tracker decides.
    ysp_eye('cal_start', h, 'calibrate');
    seen = 0;
    while true
        c = ysp_eye('cal_poll', h);
        if strcmp(c.state, 'result')
            fprintf('calibration result %d %s\n', c.result, c.message);
            ysp_eye('cal_accept', h);          % keep; 'cal_stop' discards
        elseif any(strcmp(c.state, {'done', 'failed', 'aborted'}))
            fprintf('calibration: %s\n', c.state);
            break;
        elseif c.visible && c.target_seq ~= seen
            seen = c.target_seq;
            fprintf('target at %g %g\n', c.x, c.y);   % draw it here
            if ~real, ysp_eye('cal_accept', h); end   % the operator accepts on a real tracker
        end
        pause(0.016);
    end

    ysp_eye('file_open', h, 'demo.edf');
    ysp_eye('record_start', h);
    for trial = 1:3
        onset = ysp_eye('now') + 0.05;                % the flip time of the stimulus
        ysp_eye('mark', h, sprintf('TRIAL %d TARGET_ON', trial), onset);
        g = [];
        while ysp_eye('now') < onset + 0.5
            g = ysp_eye('newest_row', h);             % [t xl yl xr yr ...], [] before the first sample
            % gaze-contingent drawing uses g(2), g(3) here
            pause(0.016);
        end
        if ~isempty(g), fprintf('trial %d last gaze %.0f %.0f\n', trial, g(2), g(3)); end
    end
    ysp_eye('record_stop', h);

    S = ysp_eye('samples', h);                        % columns: S.t, S.x (n x 2, [left right]), ...
    ev = ysp_eye('events', h);                        % the shared event layout
    fprintf('%d samples, %d events\n', numel(S.t), numel(ev));
    ysp_eye('file_close', h);
    dest = [tempname() '.edf'];
    fprintf('%d bytes in %s\n', ysp_eye('file_receive', h, '', dest), dest);
end

function close_quietly(h)
    try
        ysp_eye('close', h);
    catch
    end
end
