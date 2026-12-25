import { Component, type ReactNode } from 'react';
import { Act } from './form';

// React removes everything up to the nearest boundary when a component throws, for example on an answer without a
// field that it needs. So one bad answer closes only its own box, and the rest of the terminal stays.
export default class Boundary extends Component<{ name: string; children: ReactNode }, { failed: boolean }> {
  state = { failed: false };
  static getDerivedStateFromError() {
    return { failed: true };
  }
  render() {
    if (!this.state.failed) return this.props.children;
    return (
      <div className="bar">
        <span role="alert" className="warn">
          {`${this.props.name.toUpperCase()} CANNOT SHOW AN ANSWER OF THE BACKEND. A COMMAND THAT YOU SENT CAN STILL HAVE RUN.`}
        </span>
        <Act onClick={() => this.setState({ failed: false })}>Open it again</Act>
      </div>
    );
  }
}
