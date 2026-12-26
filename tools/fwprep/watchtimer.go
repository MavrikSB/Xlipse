// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"fmt"
	"io"
	"os"
	"time"

	"github.com/blacktop/go-plist"
)

func watchTimerEvent(data []byte) (time.Time, error) {
	var domain struct {
		MTAlarmLastTriggerDate time.Time
		MTAlarms               struct {
			MTAlarms []map[string]struct {
				MTAlarmFireDate    time.Time
				MTAlarmDismissDate time.Time
			}
		}
		MTTimerLastTriggerDate time.Time
		MTTimers               struct {
			MTTimers []map[string]struct {
				MTTimerFiredDate     time.Time
				MTTimerDismissedDate time.Time
			}
		}
	}
	if _, err := plist.Unmarshal(data, &domain); err != nil {
		return time.Time{}, err
	}
	var latest time.Time
	trigger := domain.MTAlarmLastTriggerDate
	for _, entry := range domain.MTAlarms.MTAlarms {
		a := entry["$MTAlarm"]
		if !trigger.IsZero() && a.MTAlarmFireDate.Equal(trigger) && a.MTAlarmDismissDate.Before(trigger) {
			latest = trigger
			break
		}
	}
	trigger = domain.MTTimerLastTriggerDate
	if !trigger.After(latest) {
		return latest, nil
	}

	for _, entry := range domain.MTTimers.MTTimers {
		t := entry["$MTTimer"]
		if t.MTTimerFiredDate.Sub(trigger).Abs() < time.Second && t.MTTimerDismissedDate.Before(t.MTTimerFiredDate) {
			return trigger, nil
		}
	}
	return latest, nil
}

func watchTimerCmd() error {
	data, err := io.ReadAll(io.LimitReader(os.Stdin, 1<<20))
	if err != nil {
		return err
	}
	trigger, err := watchTimerEvent(data)
	if err != nil {
		return err
	}
	if !trigger.IsZero() {
		fmt.Println(trigger.UnixMilli())
	}
	return nil
}
