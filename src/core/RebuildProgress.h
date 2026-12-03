#pragma once

#include <QString>

namespace nixm {

/// Turns the output of nixos-rebuild into a progress estimate.
///
/// Nix prints a plan before it starts ("these 12 derivations will be built",
/// "these 40 paths will be fetched") and then one line per item as it begins
/// ("building '…drv'...", "copying path '…' from '…'..."), even when its output
/// is a pipe rather than a terminal. Counting those against the plan gives a
/// real fraction for the slow part. Evaluation has no such signal, so it is
/// reported as indeterminate; activation is the short tail at the end.
class RebuildProgress
{
public:
    enum Phase { Evaluating, Building, Activating, Finished };

    void reset();
    /// Feed raw output in whatever chunks it arrives; partial lines are kept
    /// until their end shows up. Returns true when the estimate changed.
    bool feed(const QString &chunk);

    Phase phase() const { return m_phase; }
    /// 0–100, or -1 while there is nothing to measure against.
    int percent() const;
    /// One line for a status label: "Building 3 of 12 · firefox-133.0".
    QString description() const;

private:
    bool handleLine(const QString &line);

    Phase m_phase = Evaluating;
    QString m_partial;
    int m_buildTotal = 0;
    int m_built = 0;
    int m_fetchTotal = 0;
    int m_fetched = 0;
    QString m_current;   // name of whatever started most recently
};

} // namespace nixm
